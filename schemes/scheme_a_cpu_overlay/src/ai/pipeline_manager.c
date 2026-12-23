#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <pthread.h>
#include <stdatomic.h>

#include "config.h"
#include "pipeline_manager.h"
#include "video_capture_manager.h"
#include "encoder_manager.h"
#include "stream_manager.h"
#include "infer_manager.h"
#include "image_proc_manager.h"
#include "overlay_manager.h"
#include "frame_ref.h"
#include "frame_queue.h"
#include "latest_slot.h"
#include "result_store.h"
#include "metrics.h"

#define RELEASE_RING_MAX 32
#define ENCODE_QUEUE_MAX 3

typedef struct
{
    AppConfig cfg;

    FrameQueue  encode_q;
    LatestSlot  detect_slot;
    ResultStore result;

    InferDevice     *infer;
    int              infer_inited;
    int              ai_ready;
    int              overlay_ready;
    int              image_proc_inited;

    int              cleaned;
    int              stream_inited;
    int              stream_started;
    int              video_inited;
    int              encoder_inited;
    int              capture_started;

    int              overlay_fd;
    unsigned char   *overlay_ptr;
    size_t           overlay_size;
    int              overlay_stride;

    pthread_t        cap_tid;
    pthread_t        enc_tid;
    pthread_t        det_tid;
    int              cap_started;
    int              enc_started;
    int              det_started;

    atomic_int       running;
    uint64_t         frame_seq;
    uint64_t         detect_count;

    pthread_mutex_t  release_lock;
    int              release_idx[RELEASE_RING_MAX];
    int              release_count;
} Pipeline;

static Pipeline g_pipeline;

/* encoder -> stream 的适配回调；main 不直接接触 stream */
int pipeline_encoder_packet(void *ctx, const uint8_t *data,
                            size_t len, int64_t pts);

static void pipeline_release_cb(void *ctx, const VideoFrame *frame)
{
    Pipeline *p = (Pipeline *)ctx;

    if (!p || !frame)
        return;

    pthread_mutex_lock(&p->release_lock);
    if (p->release_count < RELEASE_RING_MAX) {
        p->release_idx[p->release_count++] = frame->index;
    } else {
        fprintf(stderr, "pipeline: release ring full\n");
    }
    pthread_mutex_unlock(&p->release_lock);
}

static int pipeline_release_pending(Pipeline *p)
{
    int n;

    pthread_mutex_lock(&p->release_lock);
    n = p->release_count;
    pthread_mutex_unlock(&p->release_lock);
    return n;
}

static void pipeline_drain_release(Pipeline *p)
{
    int idx[RELEASE_RING_MAX];
    int n = 0;

    pthread_mutex_lock(&p->release_lock);
    n = p->release_count;
    if (n > 0) {
        memcpy(idx, p->release_idx, (size_t)n * sizeof(int));
        p->release_count = 0;
    }
    pthread_mutex_unlock(&p->release_lock);

    for (int i = 0; i < n; ++i) {
        VideoFrame f;
        memset(&f, 0, sizeof(f));
        f.index = idx[i];
        if (video_release(CAMERA_A, &f) < 0)
            fprintf(stderr, "pipeline: QBUF index %d failed\n", idx[i]);
    }
}

static void *capture_thread(void *arg)
{
    Pipeline *p = (Pipeline *)arg;

    pthread_setname_np(pthread_self(), "cap");

    while (atomic_load_explicit(&p->running, memory_order_relaxed)) {
        VideoFrame frame;
        FrameRef *ref;
        int ret;

        pipeline_drain_release(p);

        memset(&frame, 0, sizeof(frame));
        ret = video_capture(CAMERA_A, &frame);
        if (ret == 0)
            continue;
        if (ret < 0) {
            if (atomic_load_explicit(&p->running, memory_order_relaxed))
                fprintf(stderr, "pipeline: capture fatal\n");
            break;
        }

        frame.frame_id = ++p->frame_seq;
        frame.pts_us = result_now_us();
        frame.pts = (int64_t)frame.frame_id;

        ref = frame_ref_create(&frame, pipeline_release_cb, p);
        if (!ref) {
            VideoFrame f = frame;
            video_release(CAMERA_A, &f);
            continue;
        }

        frame_ref_get(ref);
        {
            int qret = frame_queue_push(&p->encode_q, ref);
            if (qret == 1)
                metrics_encode_drop();
        }

        if (p->ai_ready) {
            frame_ref_get(ref);
            {
                int sret = latest_slot_put(&p->detect_slot, ref);
                if (sret == 1)
                    metrics_detect_replace();
            }
        }

        frame_ref_put(ref);
        metrics_cap();
    }

    pipeline_drain_release(p);
    return NULL;
}

static void *encode_thread(void *arg)
{
    Pipeline *p = (Pipeline *)arg;

    pthread_setname_np(pthread_self(), "enc");

    while (1) {
        FrameRef *ref = frame_queue_pop(&p->encode_q);
        const VideoFrame *src;
        uint64_t frame_id;
        int64_t frame_pts;
        int encoded = 0;

        if (!ref)
            break;

        src = frame_ref_frame(ref);
        frame_id = ref->frame_id;
        frame_pts = ref->pts_us;

        if (p->ai_ready && p->overlay_ready && p->overlay_ptr) {
            int64_t copy_t0 = result_now_us();
            int copy_ret = image_proc_copy_nv12(src, p->overlay_fd, p->overlay_ptr,
                                                p->cfg.width, p->cfg.height,
                                                p->overlay_stride);
            metrics_copy((double)(result_now_us() - copy_t0) / 1000.0);

            if (copy_ret == 0) {
                InferResult result;
                VideoFrame ef;

                frame_ref_put(ref);
                ref = NULL;

                if (result_store_select(&p->result, frame_id,
                                        p->cfg.ai_result_ttl_ms,
                                        &result)) {
                    metrics_overlay_lag(
                        (double)(frame_pts - result.src_pts_us) / 1000.0);
                    overlay_draw(&result);
                }

                memset(&ef, 0, sizeof(ef));
                ef.fd = p->overlay_fd;
                ef.size = p->overlay_size;
                ef.index = 0;
                ef.width = p->cfg.width;
                ef.height = p->cfg.height;
                ef.hor_stride = p->overlay_stride;
                ef.ver_stride = p->cfg.height;
                ef.format = VIDEO_FORMAT_NV12;
                ef.frame_id = frame_id;
                ef.pts = (int64_t)frame_id;

                encoded = (encoder_encode(ENCODER_A, &ef) == 0);
            }
        }

        if (!encoded) {
            encoded = (encoder_encode(ENCODER_A, src) == 0);
        }

        if (ref)
            frame_ref_put(ref);

        if (!encoded)
            fprintf(stderr, "pipeline: encode failed\n");

        metrics_pipeline_state(frame_queue_count(&p->encode_q),
                               latest_slot_pending(&p->detect_slot),
                               pipeline_release_pending(p));
        metrics_tick(stream_queue_depth(STREAM_A));
    }
    return NULL;
}

static void *detect_thread(void *arg)
{
    Pipeline *p = (Pipeline *)arg;
    int64_t interval_us = 1000000 / p->cfg.ai_detect_fps;

    pthread_setname_np(pthread_self(), "det");

    while (1) {
        FrameRef *ref = latest_slot_wait(&p->detect_slot);
        const VideoFrame *src;
        uint64_t frame_id;
        int64_t src_pts;
        int input_fd, iw, ih, is;
        const unsigned char *input_rgb;
        ImageTransform tf;
        InferResult result;
        int64_t t0, elapsed;

        if (!ref)
            break;

        src = frame_ref_frame(ref);
        frame_id = ref->frame_id;
        src_pts = ref->pts_us;

        input_fd = p->infer->ops->input_fd(p->infer);
        iw = p->infer->ops->input_width(p->infer);
        ih = p->infer->ops->input_height(p->infer);
        is = p->infer->ops->input_stride(p->infer);
        input_rgb = p->infer->ops->input_rgb(p->infer);

        t0 = result_now_us();
        if (image_proc_letterbox(src, input_fd, (void *)input_rgb,
                                 iw, ih, is, &tf) < 0) {
            frame_ref_put(ref);
            metrics_detect_fail();
            fprintf(stderr, "pipeline: letterbox failed\n");
            continue;
        }
        double preprocess_ms = (double)(result_now_us() - t0) / 1000.0;
        frame_ref_put(ref);

        if (p->infer->ops->run(p->infer) < 0) {
            metrics_detect_fail();
            continue;
        }
        if (p->infer->ops->get_result(p->infer, &result) < 0) {
            metrics_detect_fail();
            continue;
        }

        result.src_frame_id = frame_id;
        result.src_pts_us = src_pts;
        result.done_us = result_now_us();

        for (int i = 0; i < result.count; ++i) {
            InferBox *b = &result.boxes[i];
            b->x1 = (b->x1 - tf.pad_x) / tf.scale;
            b->y1 = (b->y1 - tf.pad_y) / tf.scale;
            b->x2 = (b->x2 - tf.pad_x) / tf.scale;
            b->y2 = (b->y2 - tf.pad_y) / tf.scale;
            if (b->x1 < 0) b->x1 = 0;
            if (b->y1 < 0) b->y1 = 0;
            if (b->x2 >= p->cfg.width) b->x2 = p->cfg.width - 1;
            if (b->y2 >= p->cfg.height) b->y2 = p->cfg.height - 1;
        }

        result_store_publish(&p->result, &result);
        metrics_detect(result.count, result.infer_ms, preprocess_ms);

        p->detect_count++;
        if ((p->detect_count % 30) == 0) {
            printf("detect: %llu frames, boxes=%d, infer=%.1f ms\n",
                   (unsigned long long)p->detect_count,
                   result.count, result.infer_ms);
        }

        elapsed = result_now_us() - t0;
        if (elapsed < interval_us)
            usleep((useconds_t)(interval_us - elapsed));
    }
    return NULL;
}

static void pipeline_cleanup(Pipeline *p)
{
    if (p->cleaned)
        return;
    p->cleaned = 1;

    atomic_store(&p->running, 0);
    frame_queue_stop(&p->encode_q);
    latest_slot_stop(&p->detect_slot);

    if (p->cap_started) {
        pthread_join(p->cap_tid, NULL);
        p->cap_started = 0;
    }
    if (p->enc_started) {
        pthread_join(p->enc_tid, NULL);
        p->enc_started = 0;
    }
    if (p->det_started) {
        pthread_join(p->det_tid, NULL);
        p->det_started = 0;
    }

    /* 先把所有 FrameRef 释放回 V4L2，再 stop/close */
    frame_queue_deinit(&p->encode_q);
    latest_slot_deinit(&p->detect_slot);
    pipeline_drain_release(p);

    if (p->capture_started) {
        video_capture_stop(CAMERA_A);
        p->capture_started = 0;
    }
    if (p->encoder_inited) {
        encoder_system_end();
        p->encoder_inited = 0;
    }
    if (p->video_inited) {
        video_capture_end(CAMERA_A);
        p->video_inited = 0;
    }
    if (p->infer) {
        if (p->infer->ops && p->infer->ops->destroy)
            p->infer->ops->destroy(p->infer);
        p->infer = NULL;
    }
    if (p->infer_inited) {
        infer_system_deinit();
        p->infer_inited = 0;
    }
    if (p->overlay_ready) {
        overlay_system_deinit();
        p->overlay_ready = 0;
    }
    if (p->image_proc_inited) {
        image_proc_system_deinit();
        p->image_proc_inited = 0;
    }
    if (p->stream_started || p->stream_inited) {
        stream_system_end();
        p->stream_started = 0;
        p->stream_inited = 0;
    }

    result_store_deinit(&p->result);
    pthread_mutex_destroy(&p->release_lock);
}

int pipeline_system_init(const AppConfig *cfg)
{
    Pipeline *p = &g_pipeline;
    StreamConfig scfg;
    EncoderConfig ecfg;
    char desc[80];
    int ret;

    if (!cfg)
        return -1;

    memset(p, 0, sizeof(*p));
    p->cfg = *cfg;
    p->overlay_fd = -1;
    atomic_init(&p->running, 0);
    pthread_mutex_init(&p->release_lock, NULL);

    if (frame_queue_init(&p->encode_q, ENCODE_QUEUE_MAX) < 0)
        return -1;
    if (latest_slot_init(&p->detect_slot) < 0)
        return -1;
    if (result_store_init(&p->result) < 0)
        return -1;

    snprintf(desc, sizeof(desc), "RK3568 OV8858 %dx%d@%d + YOLOv8",
             cfg->width, cfg->height, cfg->fps);

    scfg.rtsp_port = cfg->rtsp_port;
    scfg.stream_name = cfg->stream_name;
    scfg.description = desc;
    scfg.fps = cfg->fps;
    scfg.queue_max = cfg->queue_max;

    if (stream_system_init(&scfg) < 0)
        goto fail;
    p->stream_inited = 1;
    if (stream_start(STREAM_A) < 0)
        goto fail;
    p->stream_started = 1;

    if (video_capture_system_init(cfg->width, cfg->height) < 0)
        goto fail;
    p->video_inited = 1;

    ecfg.width = cfg->width;
    ecfg.height = cfg->height;
    ecfg.fps = cfg->fps;
    ecfg.bitrate = cfg->bitrate;
    ecfg.gop = cfg->gop;
    ecfg.out_path = NULL;
    ecfg.user = NULL;
    ecfg.on_packet = pipeline_encoder_packet;

    if (encoder_system_init(&ecfg) < 0)
        goto fail;
    p->encoder_inited = 1;

    if (image_proc_system_init() < 0)
        goto fail;
    p->image_proc_inited = 1;

    if (cfg->ai_enable) {
        if (infer_system_init() < 0) {
            fprintf(stderr, "pipeline: infer system init failed, AI disabled\n");
        } else {
            p->infer_inited = 1;
            p->infer = infer_select("yolov8");
            if (!p->infer || !p->infer->ops || !p->infer->ops->init ||
                p->infer->ops->init(p->infer, cfg->ai_model,
                                    0.35f, 0.45f) < 0) {
                fprintf(stderr, "pipeline: model init failed, AI disabled\n");
                if (p->infer && p->infer->ops && p->infer->ops->destroy)
                    p->infer->ops->destroy(p->infer);
                p->infer = NULL;
                infer_system_deinit();
                p->infer_inited = 0;
            } else {
                p->ai_ready = 1;
            }
        }

        if (p->ai_ready && cfg->ai_overlay) {
            if (overlay_system_init(cfg->width, cfg->height,
                                    cfg->width, cfg->height) < 0) {
                fprintf(stderr, "pipeline: overlay init failed, overlay off\n");
            } else {
                p->overlay_fd = overlay_fd();
                p->overlay_ptr = (unsigned char *)overlay_ptr();
                p->overlay_stride = cfg->width;
                p->overlay_size = (size_t)cfg->width * cfg->height * 3 / 2;
                p->overlay_ready = (p->overlay_fd >= 0 && p->overlay_ptr);
                if (!p->overlay_ready) {
                    fprintf(stderr, "pipeline: overlay fd/ptr invalid\n");
                    overlay_system_deinit();
                }
            }
        }
    }

    printf("pipeline: ai=%d overlay=%d detect=%dfps ttl=%dms\n",
           p->ai_ready, p->overlay_ready,
           cfg->ai_detect_fps, cfg->ai_result_ttl_ms);
    return 0;

fail:
    ret = -1;
    pipeline_cleanup(p);
    return ret;
}

/* 由 encoder 的 packet 回调调用，保持 main 不直接接触 stream */
int pipeline_encoder_packet(void *ctx, const uint8_t *data,
                            size_t len, int64_t pts)
{
    (void)ctx;
    return stream_push(STREAM_A, data, len, pts);
}

int pipeline_start(void)
{
    Pipeline *p = &g_pipeline;

    if (!p->stream_started || !p->video_inited || !p->encoder_inited)
        return -1;

    atomic_store(&p->running, 1);

    if (pthread_create(&p->enc_tid, NULL, encode_thread, p) != 0) {
        fprintf(stderr, "pipeline: create encode thread failed\n");
        goto fail;
    }
    p->enc_started = 1;

    if (p->ai_ready) {
        if (pthread_create(&p->det_tid, NULL, detect_thread, p) != 0) {
            fprintf(stderr, "pipeline: create detect thread failed\n");
            goto fail;
        }
        p->det_started = 1;
    }

    if (pthread_create(&p->cap_tid, NULL, capture_thread, p) != 0) {
        fprintf(stderr, "pipeline: create capture thread failed\n");
        goto fail;
    }
    p->cap_started = 1;

    if (video_capture_start(CAMERA_A) < 0) {
        fprintf(stderr, "pipeline: capture start failed\n");
        goto fail;
    }
    p->capture_started = 1;

    printf("pipeline: started (capture/encode%s)\n",
           p->ai_ready ? "/detect" : "");
    return 0;

fail:
    pipeline_cleanup(p);
    return -1;
}

void pipeline_stop(void)
{
    pipeline_cleanup(&g_pipeline);
}
