/*
 * live555_stream.cpp —— StreamDevice 的 live555 实现
 *
 * 数据流：
 *   encoder push(Annex-B) -> 拆 NAL -> 队列 -> NalSource(FramedSource)
 *     -> H264VideoStreamDiscreteFramer -> H264VideoRTPSink -> RTP
 *
 * 线程：
 *   push() 在采集/编码线程调用，只做解析 + 入队 + triggerEvent
 *   doEventLoop() 在独立线程，负责 RTSP/RTP 和取 NAL
 */

#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstdlib>

#include <deque>
#include <vector>
#include <mutex>
#include <thread>
#include <atomic>
#include <pthread.h>

#include <sys/time.h>

#include "stream_manager.h"
#include "metrics.h"

#include <UsageEnvironment.hh>
#include <BasicUsageEnvironment.hh>
#include <liveMedia.hh>

namespace {

struct Nal
{
    std::vector<uint8_t> data;   /* 不含起始码 */
    int64_t pts;
};

class NalQueue
{
public:
    explicit NalQueue(size_t max) : max_(max) {}

    bool push(Nal&& n)
    {
        std::lock_guard<std::mutex> lk(m_);
        bool dropped = false;
        if (q_.size() >= max_)
        {
            q_.pop_front();          /* 队列满：丢最旧的一帧，保证低延迟 */
            dropped = true;
        }
        q_.push_back(std::move(n));
        return !dropped;
    }

    bool pop(Nal& out)
    {
        std::lock_guard<std::mutex> lk(m_);
        if (q_.empty())
            return false;
        out = std::move(q_.front());
        q_.pop_front();
        return true;
    }

    size_t size()
    {
        std::lock_guard<std::mutex> lk(m_);
        return q_.size();
    }

    void clear()
    {
        std::lock_guard<std::mutex> lk(m_);
        q_.clear();
    }

    void set_max(size_t m)
    {
        std::lock_guard<std::mutex> lk(m_);
        max_ = (m > 0) ? m : 1;
        while (q_.size() > max_)
            q_.pop_front();
    }

private:
    std::deque<Nal> q_;
    std::mutex m_;
    size_t max_;
};

struct StreamPriv;

class NalSource : public FramedSource
{
public:
    static NalSource* createNew(UsageEnvironment& env, StreamPriv* priv, int fps)
    {
        return new NalSource(env, priv, fps);
    }

    void notifyData();               /* 由 push() 触发的回调调用 */
    void requireKeyFrame();          /* 新客户端：等下一个 IDR 再交付 */

protected:
    NalSource(UsageEnvironment& env, StreamPriv* priv, int fps)
        : FramedSource(env), fPriv(priv), fFps(fps > 0 ? fps : 15)
    {
        metrics_rtsp_client_inc();
    }

    ~NalSource() override;

    void doGetNextFrame() override;

private:
    void deliverOne();

    StreamPriv* fPriv;
    int         fFps;
    bool        fWaiting = false;    /* 上次 doGetNextFrame 时队列为空 */
    bool        fNeedKeyFrame = true;/* 新客户端从 IDR 开始，避免花屏 */
};

struct StreamPriv
{
    StreamConfig cfg;

    NalQueue queue{10};

    std::mutex sps_mutex;
    std::vector<uint8_t> sps;
    std::vector<uint8_t> pps;

    TaskScheduler*    sched = nullptr;
    UsageEnvironment* env   = nullptr;
    RTSPServer*       server = nullptr;
    ServerMediaSession* sms  = nullptr;

    std::thread thread;
    EventLoopWatchVariable watch{0};
    std::atomic<bool> running{false};

    std::mutex src_mutex;
    NalSource* source = nullptr;

    EventTriggerId dataEvent = 0;

    static void onDataEvent(void* clientData)
    {
        auto* p = static_cast<StreamPriv*>(clientData);
        NalSource* s = nullptr;
        {
            std::lock_guard<std::mutex> lk(p->src_mutex);
            s = p->source;
        }
        if (s)
            s->notifyData();
    }
};

static StreamPriv g_priv;

NalSource::~NalSource()
{
    metrics_rtsp_client_dec();
    std::lock_guard<std::mutex> lk(fPriv->src_mutex);
    if (fPriv->source == this)
        fPriv->source = nullptr;
}

/* ---------------- NAL 拆分 ---------------- */

static size_t find_start_code(const uint8_t* d, size_t len, size_t from, size_t* scLen)
{
    for (size_t i = from; i + 3 < len; ++i)
    {
        if (d[i] == 0 && d[i + 1] == 0)
        {
            if (d[i + 2] == 1)
            {
                *scLen = 3;
                return i;
            }
            if (i + 4 < len && d[i + 2] == 0 && d[i + 3] == 1)
            {
                *scLen = 4;
                return i;
            }
        }
    }
    return SIZE_MAX;
}

static void parse_annexb(StreamPriv& p, const uint8_t* data, size_t len, int64_t pts)
{
    /* 没有客户端时只更新 SPS/PPS，不往队列里堆帧 */
    bool has_consumer;
    {
        std::lock_guard<std::mutex> lk(p.src_mutex);
        has_consumer = (p.source != nullptr);
    }

    size_t pos = 0;
    size_t scLen = 0;
    size_t sc = find_start_code(data, len, pos, &scLen);

    while (sc != SIZE_MAX)
    {
        size_t nal_start = sc + scLen;
        size_t next_scLen = 0;
        size_t next = find_start_code(data, len, nal_start, &next_scLen);
        size_t nal_end = (next == SIZE_MAX) ? len : next;

        if (nal_end > nal_start)
        {
            uint8_t type = data[nal_start] & 0x1F;

            if (type == 7)          /* SPS */
            {
                std::lock_guard<std::mutex> lk(p.sps_mutex);
                p.sps.assign(data + nal_start, data + nal_end);
            }
            else if (type == 8)     /* PPS */
            {
                std::lock_guard<std::mutex> lk(p.sps_mutex);
                p.pps.assign(data + nal_start, data + nal_end);
            }

            /* 只推送解码需要的 NAL：SPS/PPS/IDR/非 IDR 切片 */
            if (has_consumer &&
                (type == 1 || type == 5 || type == 7 || type == 8))
            {
                size_t nlen = nal_end - nal_start;
                Nal n;
                n.data.assign(data + nal_start, data + nal_end);
                n.pts = pts;
                if (p.queue.push(std::move(n)))
                    metrics_enq(nlen);
                else
                    metrics_drop_full();
            }
            else if (type == 1 || type == 5 || type == 7 || type == 8)
            {
                metrics_drop_noconsumer();
            }
        }

        sc = next;
        scLen = next_scLen;
    }

    if (has_consumer && p.sched && p.dataEvent != 0 && p.running.load())
        p.sched->triggerEvent(p.dataEvent, &p);
}

/* ---------------- FramedSource ---------------- */

void NalSource::deliverOne()
{
    Nal n;

    for (;;)
    {
        if (!fPriv->queue.pop(n))
        {
            fWaiting = true;
            return;
        }

        uint8_t type = n.data.empty() ? 0 : (n.data[0] & 0x1F);

        /* 新客户端：P 帧先丢掉，SPS/PPS 放行，等到 IDR 再开始 */
        if (fNeedKeyFrame && type != 5 && type != 7 && type != 8)
        {
            metrics_drop_wait_idr();
            continue;
        }

        if (type == 5)
            fNeedKeyFrame = false;

        break;
    }

    fWaiting = false;

    if (n.data.size() > fMaxSize)
    {
        fFrameSize = fMaxSize;
        fNumTruncatedBytes = n.data.size() - fMaxSize;
    }
    else
    {
        fFrameSize = n.data.size();
        fNumTruncatedBytes = 0;
    }

    memcpy(fTo, n.data.data(), fFrameSize);

    gettimeofday(&fPresentationTime, nullptr);
    fDurationInMicroseconds = 1000000 / fFps;

    afterGetting(this);
    metrics_sent(n.data.size());
}

void NalSource::doGetNextFrame()
{
    deliverOne();
}

void NalSource::notifyData()
{
    if (fWaiting)
        deliverOne();
}

void NalSource::requireKeyFrame()
{
    fNeedKeyFrame = true;
}

/* ---------------- 子会话 ---------------- */

class StreamSubsession : public OnDemandServerMediaSubsession
{
public:
    static StreamSubsession* createNew(UsageEnvironment& env, StreamPriv* priv)
    {
        return new StreamSubsession(env, priv);
    }

protected:
    StreamSubsession(UsageEnvironment& env, StreamPriv* priv)
        : OnDemandServerMediaSubsession(env, True), fPriv(priv) {}

    ~StreamSubsession() override = default;

    FramedSource* createNewStreamSource(unsigned /*clientSessionId*/,
                                        unsigned& estBitrate) override
    {
        estBitrate = 2000;   /* kbps，仅用于带宽估计 */

        /* 客户端连上时丢掉之前积压的旧帧，避免从十几秒前开始播 */
        fPriv->queue.clear();

        NalSource* src = NalSource::createNew(envir(), fPriv, fPriv->cfg.fps);
        src->requireKeyFrame();     /* 新客户端从下一个 IDR 开始 */
        {
            std::lock_guard<std::mutex> lk(fPriv->src_mutex);
            fPriv->source = src;
        }
        return H264VideoStreamDiscreteFramer::createNew(envir(), src);
    }

    RTPSink* createNewRTPSink(Groupsock* rtpGroupsock,
                              unsigned char rtpPayloadTypeIfDynamic,
                              FramedSource* /*inputSource*/) override
    {
        std::lock_guard<std::mutex> lk(fPriv->sps_mutex);

        if (!fPriv->sps.empty() && !fPriv->pps.empty())
        {
            return H264VideoRTPSink::createNew(envir(), rtpGroupsock,
                                               rtpPayloadTypeIfDynamic,
                                               fPriv->sps.data(),
                                               (unsigned)fPriv->sps.size(),
                                               fPriv->pps.data(),
                                               (unsigned)fPriv->pps.size());
        }
        return H264VideoRTPSink::createNew(envir(), rtpGroupsock,
                                           rtpPayloadTypeIfDynamic);
    }

private:
    StreamPriv* fPriv;
};

/* ---------------- StreamDevice 实现 ---------------- */

} // namespace

int live555_init(struct StreamDevice* self, const StreamConfig* cfg)
{
    StreamPriv* p = static_cast<StreamPriv*>(self->p_priv);

    p->cfg = *cfg;
    p->queue.set_max(cfg->queue_max > 0 ? (size_t)cfg->queue_max : 10);
    p->watch.store(0);
    p->running.store(false);

    p->sched = BasicTaskScheduler::createNew();
    if (!p->sched)
    {
        fprintf(stderr, "stream: create scheduler failed\n");
        return -1;
    }

    p->env = BasicUsageEnvironment::createNew(*p->sched);
    if (!p->env)
    {
        fprintf(stderr, "stream: create env failed\n");
        delete p->sched;
        p->sched = nullptr;
        return -1;
    }

    p->dataEvent = p->sched->createEventTrigger(&StreamPriv::onDataEvent);

    /* 单个 NAL 可能远超默认 60000 字节，放大 RTP 输出缓冲，
     * 否则大 IDR 会被截断，客户端报 Invalid level prefix / corrupted macroblock。
     * 必须在创建 RTPSink 之前设置。 */
    OutPacketBuffer::maxSize = 1000000;

    p->server = RTSPServer::createNew(*p->env, Port((u_int16_t)cfg->rtsp_port));
    if (!p->server)
    {
        fprintf(stderr, "stream: create RTSP server failed: %s\n",
                p->env->getResultMsg());
        return -1;
    }

    p->sms = ServerMediaSession::createNew(*p->env, cfg->stream_name,
                                           "RK3568 camera",
                                           cfg->description ? cfg->description : "H264 stream");
    p->sms->addSubsession(StreamSubsession::createNew(*p->env, p));
    p->server->addServerMediaSession(p->sms);

    printf("stream: rtsp://<board-ip>:%d/%s\n", cfg->rtsp_port, cfg->stream_name);
    return 0;
}

int live555_start(struct StreamDevice* self)
{
    StreamPriv* p = static_cast<StreamPriv*>(self->p_priv);

    if (!p->sched || p->running.load())
        return -1;

    p->running.store(true);
    p->thread = std::thread([p]() {
        pthread_setname_np(pthread_self(), "rtsp");
        p->sched->doEventLoop(&p->watch);
    });

    printf("stream: event loop started\n");
    return 0;
}

int live555_push(struct StreamDevice* self, const uint8_t* data, size_t len, int64_t pts)
{
    StreamPriv* p = static_cast<StreamPriv*>(self->p_priv);

    if (!data || len == 0)
        return -1;

    parse_annexb(*p, data, len, pts);
    return 0;
}

void live555_stop(struct StreamDevice* self)
{
    StreamPriv* p = static_cast<StreamPriv*>(self->p_priv);

    p->running.store(false);
    p->watch.store(1);

    if (p->thread.joinable())
        p->thread.join();

    if (p->server)
    {
        Medium::close(p->server);
        p->server = nullptr;
    }

    if (p->env)
    {
        p->env->reclaim();
        p->env = nullptr;
    }

    if (p->sched)
    {
        delete p->sched;
        p->sched = nullptr;
    }

    std::lock_guard<std::mutex> lk(p->src_mutex);
    p->source = nullptr;

    printf("stream: stopped\n");
}

int live555_depth(struct StreamDevice* self)
{
    StreamPriv* p = static_cast<StreamPriv*>(self->p_priv);
    return (int)p->queue.size();
}

StreamDevice live555_stream_dev = {
    "live555_rtsp",
    &g_priv,
    live555_init,
    live555_start,
    live555_push,
    live555_depth,
    live555_stop,
    nullptr
};
