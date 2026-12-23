#include <stdio.h>
#include <stdint.h>
#include <stdatomic.h>
#include <time.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <unistd.h>
#include <dirent.h>
#include <pthread.h>

#include "metrics.h"

#define METRICS_INTERVAL_MS 5000

typedef struct
{
    atomic_uint_fast64_t cap;
    atomic_uint_fast64_t enc_pkt;
    atomic_uint_fast64_t enc_bytes;
    atomic_uint_fast64_t enq;
    atomic_uint_fast64_t sent;
    atomic_uint_fast64_t sent_bytes;
    atomic_uint_fast64_t drop_full;
    atomic_uint_fast64_t drop_noconsumer;
    atomic_uint_fast64_t drop_wait_idr;

    atomic_uint_fast64_t detect;
    atomic_uint_fast64_t detect_boxes;
    atomic_uint_fast64_t detect_fail;
    atomic_uint_fast64_t detect_replace;
    atomic_uint_fast64_t encode_drop;
    atomic_uint_fast64_t v4l2_timeout;
    atomic_uint_fast64_t rtsp_clients;

    atomic_uint_fast64_t infer_us_total;
    atomic_uint_fast64_t infer_us_max;
    atomic_uint_fast64_t infer_us_last;
    atomic_uint_fast64_t preprocess_us_total;
    atomic_uint_fast64_t copy_count;
    atomic_uint_fast64_t copy_us_total;
    atomic_uint_fast64_t overlay_lag_count;
    atomic_uint_fast64_t overlay_lag_us_total;
    atomic_uint_fast64_t overlay_lag_us_max;
    atomic_uint_fast64_t overlay_lag_us_last;
} Metrics;

static Metrics g_m;
static FILE *g_fp;
static uint64_t g_start_ms;
static uint64_t g_last_ms;

static atomic_int g_qdepth;
static atomic_int g_enc_qdepth;
static atomic_int g_detect_pending;
static atomic_int g_release_pending;

static uint64_t g_prev_cap;
static uint64_t g_prev_enc_pkt;
static uint64_t g_prev_enc_bytes;
static uint64_t g_prev_enq;
static uint64_t g_prev_sent;
static uint64_t g_prev_sent_bytes;
static uint64_t g_prev_drop_full;
static uint64_t g_prev_drop_noconsumer;
static uint64_t g_prev_drop_wait_idr;

static uint64_t g_prev_detect;
static uint64_t g_prev_detect_fail;
static uint64_t g_prev_detect_replace;
static uint64_t g_prev_encode_drop;
static uint64_t g_prev_v4l2_timeout;
static uint64_t g_prev_infer_us;
static uint64_t g_prev_preprocess_us;
static uint64_t g_prev_copy_count;
static uint64_t g_prev_copy_us;
static uint64_t g_prev_overlay_count;
static uint64_t g_prev_overlay_us;

static uint64_t g_prev_cpu_ticks;
static uint64_t g_prev_cpu_ms;

/* tick 计算出的最近一个区间速率，供 HTTP 快照读取 */
static pthread_mutex_t g_rate_lock = PTHREAD_MUTEX_INITIALIZER;
static double g_last_enc_kbps;
static double g_last_sent_kbps;
static double g_last_cap_fps;
static double g_last_enc_fps;
static double g_last_sent_fps;
static double g_last_detect_fps;

static double g_infer_avg_ms;
static double g_preprocess_avg_ms;
static double g_copy_avg_ms;
static double g_overlay_avg_ms;
static double g_overlay_max_ms;
static double g_cpu_pct;

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static uint64_t load(atomic_uint_fast64_t *p)
{
    return atomic_load_explicit(p, memory_order_relaxed);
}

static void add(atomic_uint_fast64_t *p, uint64_t v)
{
    atomic_fetch_add_explicit(p, v, memory_order_relaxed);
}

static void update_max(atomic_uint_fast64_t *p, uint64_t v)
{
    uint64_t old = atomic_load_explicit(p, memory_order_relaxed);
    while (v > old) {
        if (atomic_compare_exchange_weak_explicit(
                p, &old, v, memory_order_relaxed, memory_order_relaxed))
            break;
    }
}

/* ---------------- system sampling ---------------- */

static uint64_t read_rss_kb(void)
{
    FILE *fp = fopen("/proc/self/status", "r");
    char line[256];
    uint64_t kb = 0;

    if (!fp)
        return 0;
    while (fgets(line, sizeof(line), fp)) {
        if (!strncmp(line, "VmRSS:", 6)) {
            unsigned long v = 0;
            if (sscanf(line + 6, "%lu", &v) == 1)
                kb = (uint64_t)v;
            break;
        }
    }
    fclose(fp);
    return kb;
}

static uint64_t count_fds(void)
{
    DIR *d = opendir("/proc/self/fd");
    struct dirent *e;
    uint64_t n = 0;

    if (!d)
        return 0;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.')
            continue;
        n++;
    }
    closedir(d);
    return n;
}

static int read_temp_mc(void)
{
    FILE *fp = fopen("/sys/class/thermal/thermal_zone0/temp", "r");
    int v = -1;

    if (!fp)
        return -1;
    if (fscanf(fp, "%d", &v) != 1)
        v = -1;
    fclose(fp);
    return v;
}

static int read_npu_load(void)
{
    static const char *paths[] = {
        "/sys/kernel/debug/rknpu/load",
        "/sys/kernel/debug/rknpu/load_percent",
        "/sys/class/devfreq/fdab0000.npu/load",
    };
    char buf[128];

    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
        FILE *fp = fopen(paths[i], "r");
        if (!fp)
            continue;
        if (fgets(buf, sizeof(buf), fp)) {
            char *p = strchr(buf, '%');
            int v;
            if (p)
                *p = '\0';
            if (sscanf(buf, "%d", &v) == 1) {
                fclose(fp);
                return v;
            }
        }
        fclose(fp);
    }
    return -1;
}

static uint64_t read_cpu_ticks(void)
{
    FILE *fp = fopen("/proc/self/stat", "r");
    char buf[1024];
    char *p;
    uint64_t total = 0;
    int field = 4;

    if (!fp)
        return 0;
    if (!fgets(buf, sizeof(buf), fp)) {
        fclose(fp);
        return 0;
    }
    fclose(fp);

    p = strrchr(buf, ')');
    if (!p)
        return 0;
    p++;
    while (*p == ' ')
        p++;
    if (*p)
        p++;                    /* 跳过 state 字符 */

    while (*p && field <= 15) {
        char *end;
        unsigned long long v;
        while (*p == ' ')
            p++;
        if (!*p)
            break;
        v = strtoull(p, &end, 10);
        if (end == p)
            break;
        if (field == 14 || field == 15)
            total += v;
        field++;
        p = end;
    }
    return total;
}

static double calc_cpu_pct(uint64_t now)
{
    long hz = sysconf(_SC_CLK_TCK);
    uint64_t ticks = read_cpu_ticks();
    uint64_t dt_ms;
    uint64_t dt_ticks;
    double pct;

    if (hz <= 0 || g_prev_cpu_ms == 0 || now <= g_prev_cpu_ms) {
        g_prev_cpu_ticks = ticks;
        g_prev_cpu_ms = now;
        return 0.0;
    }

    dt_ms = now - g_prev_cpu_ms;
    dt_ticks = ticks - g_prev_cpu_ticks;
    pct = (double)dt_ticks * 1000.0 / (double)hz / (double)dt_ms * 100.0;

    g_prev_cpu_ticks = ticks;
    g_prev_cpu_ms = now;
    return pct < 0.0 ? 0.0 : (pct > 999.0 ? 999.0 : pct);
}

/* ---------------- public counters ---------------- */

void metrics_init(void)
{
    memset(&g_m, 0, sizeof(g_m));
    atomic_store(&g_qdepth, 0);
    atomic_store(&g_enc_qdepth, 0);
    atomic_store(&g_detect_pending, 0);
    atomic_store(&g_release_pending, 0);

    g_prev_cap = g_prev_enc_pkt = g_prev_enc_bytes = 0;
    g_prev_enq = g_prev_sent = g_prev_sent_bytes = 0;
    g_prev_drop_full = g_prev_drop_noconsumer = g_prev_drop_wait_idr = 0;
    g_prev_detect = g_prev_detect_fail = g_prev_detect_replace = 0;
    g_prev_encode_drop = g_prev_v4l2_timeout = 0;
    g_prev_infer_us = g_prev_preprocess_us = 0;
    g_prev_copy_count = g_prev_copy_us = 0;
    g_prev_overlay_count = g_prev_overlay_us = 0;
    g_prev_cpu_ticks = 0;
    g_prev_cpu_ms = 0;

    pthread_mutex_lock(&g_rate_lock);
    g_last_enc_kbps = g_last_sent_kbps = 0.0;
    g_last_cap_fps = g_last_enc_fps = g_last_sent_fps = 0.0;
    g_last_detect_fps = 0.0;
    g_infer_avg_ms = g_preprocess_avg_ms = g_copy_avg_ms = 0.0;
    g_overlay_avg_ms = g_overlay_max_ms = 0.0;
    g_cpu_pct = 0.0;
    pthread_mutex_unlock(&g_rate_lock);

    g_start_ms = now_ms();
    g_last_ms = g_start_ms;
    g_prev_cpu_ms = g_start_ms;
    g_prev_cpu_ticks = read_cpu_ticks();

    const char *path = getenv("RK_METRICS_FILE");
    if (!path || !*path)
        path = "metrics.csv";

    g_fp = fopen(path, "w");
    if (!g_fp) {
        fprintf(stderr, "metrics: fopen %s failed: %s\n", path, strerror(errno));
        return;
    }
    fprintf(stderr, "metrics: writing %s\n", path);

    fprintf(g_fp,
            "t_ms,cap,enc_pkt,enq,sent,drop_full,drop_noconsumer,drop_wait_idr,"
            "detect,detect_fail,detect_replace,encode_drop,v4l2_timeout,"
            "detect_fps,infer_avg_ms,infer_max_ms,preprocess_avg_ms,copy_avg_ms,"
            "overlay_lag_avg_ms,overlay_lag_max_ms,"
            "q,enc_q,detect_pending,release_pending,rtsp_clients,"
            "rss_kb,fd_count,temp_mc,npu_load,cpu_pct,"
            "enc_kbps,sent_kbps,cap_fps,enc_fps,sent_fps\n");
    fflush(g_fp);
}

void metrics_close(void)
{
    if (g_fp) {
        fflush(g_fp);
        fclose(g_fp);
        g_fp = NULL;
    }
}

void metrics_cap(void) { add(&g_m.cap, 1); }

void metrics_enc_pkt(size_t bytes)
{
    add(&g_m.enc_pkt, 1);
    add(&g_m.enc_bytes, bytes);
}

void metrics_enq(size_t bytes)
{
    (void)bytes;
    add(&g_m.enq, 1);
}

void metrics_sent(size_t bytes)
{
    add(&g_m.sent, 1);
    add(&g_m.sent_bytes, bytes);
}

void metrics_drop_full(void) { add(&g_m.drop_full, 1); }
void metrics_drop_noconsumer(void) { add(&g_m.drop_noconsumer, 1); }
void metrics_drop_wait_idr(void) { add(&g_m.drop_wait_idr, 1); }

void metrics_detect(int boxes, double infer_ms, double preprocess_ms)
{
    uint64_t ius;
    uint64_t pus;

    add(&g_m.detect, 1);
    if (boxes > 0)
        add(&g_m.detect_boxes, (uint64_t)boxes);

    ius = (uint64_t)(infer_ms * 1000.0 + 0.5);
    pus = (uint64_t)(preprocess_ms * 1000.0 + 0.5);
    add(&g_m.infer_us_total, ius);
    add(&g_m.preprocess_us_total, pus);
    atomic_store(&g_m.infer_us_last, ius);
    update_max(&g_m.infer_us_max, ius);
}

void metrics_detect_fail(void) { add(&g_m.detect_fail, 1); }
void metrics_detect_replace(void) { add(&g_m.detect_replace, 1); }
void metrics_encode_drop(void) { add(&g_m.encode_drop, 1); }
void metrics_v4l2_timeout(void) { add(&g_m.v4l2_timeout, 1); }

void metrics_copy(double ms)
{
    add(&g_m.copy_count, 1);
    add(&g_m.copy_us_total, (uint64_t)(ms * 1000.0 + 0.5));
}

void metrics_overlay_lag(double ms)
{
    uint64_t us = (uint64_t)(ms * 1000.0 + 0.5);

    add(&g_m.overlay_lag_count, 1);
    add(&g_m.overlay_lag_us_total, us);
    atomic_store(&g_m.overlay_lag_us_last, us);
    update_max(&g_m.overlay_lag_us_max, us);
}

void metrics_rtsp_client_inc(void)
{
    add(&g_m.rtsp_clients, 1);
}

void metrics_rtsp_client_dec(void)
{
    uint64_t old = load(&g_m.rtsp_clients);

    while (old > 0) {
        if (atomic_compare_exchange_weak_explicit(
                &g_m.rtsp_clients, &old, old - 1,
                memory_order_relaxed, memory_order_relaxed))
            return;
    }
}

void metrics_pipeline_state(int enc_q_depth, int detect_pending,
                            int release_pending)
{
    atomic_store(&g_enc_qdepth, enc_q_depth);
    atomic_store(&g_detect_pending, detect_pending);
    atomic_store(&g_release_pending, release_pending);
}

void metrics_snapshot(MetricsSnapshot *out)
{
    if (!out)
        return;

    memset(out, 0, sizeof(*out));

    out->cap             = load(&g_m.cap);
    out->enc_pkt         = load(&g_m.enc_pkt);
    out->enc_bytes       = load(&g_m.enc_bytes);
    out->enq             = load(&g_m.enq);
    out->sent            = load(&g_m.sent);
    out->sent_bytes      = load(&g_m.sent_bytes);
    out->drop_full       = load(&g_m.drop_full);
    out->drop_noconsumer = load(&g_m.drop_noconsumer);
    out->drop_wait_idr   = load(&g_m.drop_wait_idr);

    out->detect          = load(&g_m.detect);
    out->detect_fail     = load(&g_m.detect_fail);
    out->detect_replace  = load(&g_m.detect_replace);
    out->encode_drop     = load(&g_m.encode_drop);
    out->v4l2_timeout    = load(&g_m.v4l2_timeout);
    out->rtsp_clients    = load(&g_m.rtsp_clients);

    out->queue_depth     = atomic_load(&g_qdepth);
    out->enc_q_depth     = atomic_load(&g_enc_qdepth);
    out->detect_pending  = atomic_load(&g_detect_pending);
    out->release_pending = atomic_load(&g_release_pending);
    out->uptime_ms       = (g_start_ms != 0) ? (now_ms() - g_start_ms) : 0;

    out->infer_ms_last  = (double)load(&g_m.infer_us_last) / 1000.0;
    out->infer_ms_max   = (double)load(&g_m.infer_us_max) / 1000.0;
    out->overlay_lag_ms_last =
        (double)load(&g_m.overlay_lag_us_last) / 1000.0;
    out->overlay_lag_ms_max =
        (double)load(&g_m.overlay_lag_us_max) / 1000.0;

    out->rss_kb   = read_rss_kb();
    out->fd_count = count_fds();
    out->temp_mc  = read_temp_mc();
    out->npu_load = read_npu_load();

    pthread_mutex_lock(&g_rate_lock);
    out->enc_kbps   = g_last_enc_kbps;
    out->sent_kbps  = g_last_sent_kbps;
    out->cap_fps    = g_last_cap_fps;
    out->enc_fps    = g_last_enc_fps;
    out->sent_fps   = g_last_sent_fps;
    out->detect_fps = g_last_detect_fps;
    out->infer_ms_avg = g_infer_avg_ms;
    out->preprocess_ms_avg = g_preprocess_avg_ms;
    out->copy_ms_avg = g_copy_avg_ms;
    out->overlay_lag_ms_avg = g_overlay_avg_ms;
    out->overlay_lag_ms_max = g_overlay_max_ms > out->overlay_lag_ms_max
                            ? g_overlay_max_ms : out->overlay_lag_ms_max;
    out->cpu_pct = g_cpu_pct;
    pthread_mutex_unlock(&g_rate_lock);
}

int metrics_format_json(char *buf, size_t len)
{
    MetricsSnapshot s;

    if (!buf || len == 0)
        return -1;

    metrics_snapshot(&s);

    return snprintf(buf, len,
        "{\"uptime_ms\":%llu,\"cap\":%llu,\"enc_pkt\":%llu,\"enc_bytes\":%llu,"
        "\"enq\":%llu,\"sent\":%llu,\"sent_bytes\":%llu,"
        "\"drop_full\":%llu,\"drop_noconsumer\":%llu,\"drop_wait_idr\":%llu,"
        "\"detect\":%llu,\"detect_fail\":%llu,\"detect_replace\":%llu,"
        "\"encode_drop\":%llu,\"v4l2_timeout\":%llu,\"rtsp_clients\":%llu,"
        "\"q\":%d,\"enc_q\":%d,\"detect_pending\":%d,\"release_pending\":%d,"
        "\"enc_kbps\":%.1f,\"sent_kbps\":%.1f,"
        "\"cap_fps\":%.2f,\"enc_fps\":%.2f,\"sent_fps\":%.2f,"
        "\"detect_fps\":%.2f,"
        "\"infer_ms_last\":%.2f,\"infer_ms_avg\":%.2f,\"infer_ms_max\":%.2f,"
        "\"preprocess_ms_avg\":%.2f,\"copy_ms_avg\":%.2f,"
        "\"overlay_lag_ms_last\":%.2f,\"overlay_lag_ms_avg\":%.2f,"
        "\"overlay_lag_ms_max\":%.2f,"
        "\"cpu_pct\":%.1f,\"rss_kb\":%llu,\"fd_count\":%llu,"
        "\"temp_mc\":%d,\"npu_load\":%d}\n",
        (unsigned long long)s.uptime_ms,
        (unsigned long long)s.cap,
        (unsigned long long)s.enc_pkt,
        (unsigned long long)s.enc_bytes,
        (unsigned long long)s.enq,
        (unsigned long long)s.sent,
        (unsigned long long)s.sent_bytes,
        (unsigned long long)s.drop_full,
        (unsigned long long)s.drop_noconsumer,
        (unsigned long long)s.drop_wait_idr,
        (unsigned long long)s.detect,
        (unsigned long long)s.detect_fail,
        (unsigned long long)s.detect_replace,
        (unsigned long long)s.encode_drop,
        (unsigned long long)s.v4l2_timeout,
        (unsigned long long)s.rtsp_clients,
        s.queue_depth, s.enc_q_depth, s.detect_pending, s.release_pending,
        s.enc_kbps, s.sent_kbps, s.cap_fps, s.enc_fps, s.sent_fps,
        s.detect_fps,
        s.infer_ms_last, s.infer_ms_avg, s.infer_ms_max,
        s.preprocess_ms_avg, s.copy_ms_avg,
        s.overlay_lag_ms_last, s.overlay_lag_ms_avg, s.overlay_lag_ms_max,
        s.cpu_pct, (unsigned long long)s.rss_kb,
        (unsigned long long)s.fd_count,
        s.temp_mc, s.npu_load);
}

void metrics_tick(int queue_depth)
{
    uint64_t now;
    uint64_t cap, enc_pkt, enc_bytes, enq, sent, sent_bytes;
    uint64_t dfull, dnoc, didr;
    uint64_t detect, dfail, dreplace, edrop, vtimeout;
    uint64_t infer_us, pre_us, copy_cnt, copy_us;
    uint64_t ov_cnt, ov_us;
    uint64_t detect_delta, copy_delta, ov_delta;
    double sec;
    double enc_kbps, sent_kbps, cap_fps, enc_fps, sent_fps, detect_fps;
    double infer_avg = 0.0, pre_avg = 0.0, copy_avg = 0.0, ov_avg = 0.0;
    double cpu_pct;

    atomic_store(&g_qdepth, queue_depth);

    now = now_ms();

    if (!g_fp)
        return;

    if (now - g_last_ms < METRICS_INTERVAL_MS)
        return;

    cpu_pct = calc_cpu_pct(now);

    cap        = load(&g_m.cap);
    enc_pkt    = load(&g_m.enc_pkt);
    enc_bytes  = load(&g_m.enc_bytes);
    enq        = load(&g_m.enq);
    sent       = load(&g_m.sent);
    sent_bytes = load(&g_m.sent_bytes);
    dfull      = load(&g_m.drop_full);
    dnoc       = load(&g_m.drop_noconsumer);
    didr       = load(&g_m.drop_wait_idr);
    detect     = load(&g_m.detect);
    dfail      = load(&g_m.detect_fail);
    dreplace   = load(&g_m.detect_replace);
    edrop      = load(&g_m.encode_drop);
    vtimeout   = load(&g_m.v4l2_timeout);
    infer_us   = load(&g_m.infer_us_total);
    pre_us     = load(&g_m.preprocess_us_total);
    copy_cnt   = load(&g_m.copy_count);
    copy_us    = load(&g_m.copy_us_total);
    ov_cnt     = load(&g_m.overlay_lag_count);
    ov_us      = load(&g_m.overlay_lag_us_total);

    sec = (double)(now - g_last_ms) / 1000.0;
    if (sec <= 0.0)
        sec = 1.0;

    detect_delta = detect - g_prev_detect;
    copy_delta = copy_cnt - g_prev_copy_count;
    ov_delta = ov_cnt - g_prev_overlay_count;

    enc_kbps  = (double)(enc_bytes - g_prev_enc_bytes) * 8.0 / sec / 1000.0;
    sent_kbps = (double)(sent_bytes - g_prev_sent_bytes) * 8.0 / sec / 1000.0;
    cap_fps   = (double)(cap - g_prev_cap) / sec;
    enc_fps   = (double)(enc_pkt - g_prev_enc_pkt) / sec;
    sent_fps  = (double)(sent - g_prev_sent) / sec;
    detect_fps = (double)detect_delta / sec;

    if (detect_delta > 0)
        infer_avg = (double)(infer_us - g_prev_infer_us) / detect_delta / 1000.0;
    if (detect_delta > 0)
        pre_avg = (double)(pre_us - g_prev_preprocess_us) / detect_delta / 1000.0;
    if (copy_delta > 0)
        copy_avg = (double)(copy_us - g_prev_copy_us) / copy_delta / 1000.0;
    if (ov_delta > 0)
        ov_avg = (double)(ov_us - g_prev_overlay_us) / ov_delta / 1000.0;

    pthread_mutex_lock(&g_rate_lock);
    g_last_enc_kbps  = enc_kbps;
    g_last_sent_kbps = sent_kbps;
    g_last_cap_fps   = cap_fps;
    g_last_enc_fps   = enc_fps;
    g_last_sent_fps  = sent_fps;
    g_last_detect_fps = detect_fps;
    g_infer_avg_ms = infer_avg;
    g_preprocess_avg_ms = pre_avg;
    g_copy_avg_ms = copy_avg;
    g_overlay_avg_ms = ov_avg;
    if (ov_avg > g_overlay_max_ms)
        g_overlay_max_ms = ov_avg;
    g_cpu_pct = cpu_pct;
    pthread_mutex_unlock(&g_rate_lock);

    fprintf(g_fp,
            "%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,"
            "%llu,%llu,%llu,%llu,%llu,"
            "%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,"
            "%d,%d,%d,%d,%llu,"
            "%llu,%llu,%d,%d,%.1f,"
            "%.1f,%.1f,%.2f,%.2f,%.2f\n",
            (unsigned long long)(now - g_start_ms),
            (unsigned long long)(cap - g_prev_cap),
            (unsigned long long)(enc_pkt - g_prev_enc_pkt),
            (unsigned long long)(enq - g_prev_enq),
            (unsigned long long)(sent - g_prev_sent),
            (unsigned long long)(dfull - g_prev_drop_full),
            (unsigned long long)(dnoc - g_prev_drop_noconsumer),
            (unsigned long long)(didr - g_prev_drop_wait_idr),
            (unsigned long long)(detect - g_prev_detect),
            (unsigned long long)(dfail - g_prev_detect_fail),
            (unsigned long long)(dreplace - g_prev_detect_replace),
            (unsigned long long)(edrop - g_prev_encode_drop),
            (unsigned long long)(vtimeout - g_prev_v4l2_timeout),
            detect_fps, infer_avg,
            (double)load(&g_m.infer_us_max) / 1000.0,
            pre_avg, copy_avg, ov_avg,
            (double)load(&g_m.overlay_lag_us_max) / 1000.0,
            queue_depth,
            atomic_load(&g_enc_qdepth),
            atomic_load(&g_detect_pending),
            atomic_load(&g_release_pending),
            (unsigned long long)load(&g_m.rtsp_clients),
            (unsigned long long)read_rss_kb(),
            (unsigned long long)count_fds(),
            read_temp_mc(),
            read_npu_load(),
            cpu_pct,
            enc_kbps, sent_kbps, cap_fps, enc_fps, sent_fps);
    fflush(g_fp);

    g_prev_cap        = cap;
    g_prev_enc_pkt    = enc_pkt;
    g_prev_enc_bytes  = enc_bytes;
    g_prev_enq        = enq;
    g_prev_sent       = sent;
    g_prev_sent_bytes = sent_bytes;
    g_prev_drop_full  = dfull;
    g_prev_drop_noconsumer = dnoc;
    g_prev_drop_wait_idr   = didr;
    g_prev_detect = detect;
    g_prev_detect_fail = dfail;
    g_prev_detect_replace = dreplace;
    g_prev_encode_drop = edrop;
    g_prev_v4l2_timeout = vtimeout;
    g_prev_infer_us = infer_us;
    g_prev_preprocess_us = pre_us;
    g_prev_copy_count = copy_cnt;
    g_prev_copy_us = copy_us;
    g_prev_overlay_count = ov_cnt;
    g_prev_overlay_us = ov_us;
    g_last_ms = now;
}
