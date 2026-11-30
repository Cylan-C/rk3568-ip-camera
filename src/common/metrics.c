#include <stdio.h>
#include <stdint.h>
#include <stdatomic.h>
#include <time.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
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
} Metrics;

static Metrics g_m;
static FILE *g_fp;
static uint64_t g_start_ms;
static uint64_t g_last_ms;
static atomic_int g_qdepth;

static uint64_t g_prev_cap;
static uint64_t g_prev_enc_pkt;
static uint64_t g_prev_enc_bytes;
static uint64_t g_prev_enq;
static uint64_t g_prev_sent;
static uint64_t g_prev_sent_bytes;
static uint64_t g_prev_drop_full;
static uint64_t g_prev_drop_noconsumer;
static uint64_t g_prev_drop_wait_idr;

/* tick 计算出的最近一个区间速率，供 HTTP 快照读取 */
static pthread_mutex_t g_rate_lock = PTHREAD_MUTEX_INITIALIZER;
static double g_last_enc_kbps;
static double g_last_sent_kbps;
static double g_last_cap_fps;
static double g_last_enc_fps;
static double g_last_sent_fps;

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

void metrics_init(void)
{
    memset(&g_m, 0, sizeof(g_m));
    atomic_store(&g_qdepth, 0);

    g_prev_cap = g_prev_enc_pkt = g_prev_enc_bytes = 0;
    g_prev_enq = g_prev_sent = g_prev_sent_bytes = 0;
    g_prev_drop_full = g_prev_drop_noconsumer = g_prev_drop_wait_idr = 0;

    pthread_mutex_lock(&g_rate_lock);
    g_last_enc_kbps = g_last_sent_kbps = 0.0;
    g_last_cap_fps = g_last_enc_fps = g_last_sent_fps = 0.0;
    pthread_mutex_unlock(&g_rate_lock);

    g_start_ms = now_ms();
    g_last_ms = g_start_ms;

    const char *path = getenv("RK_METRICS_FILE");
    if (!path || !*path)
        path = "metrics.csv";

    g_fp = fopen(path, "w");
    if (!g_fp)
    {
        fprintf(stderr, "metrics: fopen %s failed: %s\n", path, strerror(errno));
        return;
    }
    fprintf(stderr, "metrics: writing %s\n", path);

    fprintf(g_fp,
            "t_ms,cap,enc_pkt,enq,sent,drop_full,drop_noconsumer,"
            "drop_wait_idr,q,enc_kbps,sent_kbps,cap_fps,enc_fps,sent_fps\n");
    fflush(g_fp);
}

void metrics_close(void)
{
    if (g_fp)
    {
        fflush(g_fp);
        fclose(g_fp);
        g_fp = NULL;
    }
}

void metrics_cap(void)
{
    atomic_fetch_add_explicit(&g_m.cap, 1, memory_order_relaxed);
}

void metrics_enc_pkt(size_t bytes)
{
    atomic_fetch_add_explicit(&g_m.enc_pkt, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&g_m.enc_bytes, bytes, memory_order_relaxed);
}

void metrics_enq(size_t bytes)
{
    (void)bytes;
    atomic_fetch_add_explicit(&g_m.enq, 1, memory_order_relaxed);
}

void metrics_sent(size_t bytes)
{
    atomic_fetch_add_explicit(&g_m.sent, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&g_m.sent_bytes, bytes, memory_order_relaxed);
}

void metrics_drop_full(void)
{
    atomic_fetch_add_explicit(&g_m.drop_full, 1, memory_order_relaxed);
}

void metrics_drop_noconsumer(void)
{
    atomic_fetch_add_explicit(&g_m.drop_noconsumer, 1, memory_order_relaxed);
}

void metrics_drop_wait_idr(void)
{
    atomic_fetch_add_explicit(&g_m.drop_wait_idr, 1, memory_order_relaxed);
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

    out->queue_depth = atomic_load(&g_qdepth);
    out->uptime_ms   = (g_start_ms != 0) ? (now_ms() - g_start_ms) : 0;

    pthread_mutex_lock(&g_rate_lock);
    out->enc_kbps  = g_last_enc_kbps;
    out->sent_kbps = g_last_sent_kbps;
    out->cap_fps   = g_last_cap_fps;
    out->enc_fps   = g_last_enc_fps;
    out->sent_fps  = g_last_sent_fps;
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
        "\"q\":%d,\"enc_kbps\":%.1f,\"sent_kbps\":%.1f,"
        "\"cap_fps\":%.2f,\"enc_fps\":%.2f,\"sent_fps\":%.2f}\n",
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
        s.queue_depth, s.enc_kbps, s.sent_kbps,
        s.cap_fps, s.enc_fps, s.sent_fps);
}

void metrics_tick(int queue_depth)
{
    uint64_t now;
    uint64_t cap, enc_pkt, enc_bytes, enq, sent, sent_bytes;
    uint64_t dfull, dnoc, didr;
    double sec;
    double enc_kbps, sent_kbps, cap_fps, enc_fps, sent_fps;

    atomic_store(&g_qdepth, queue_depth);

    if (!g_fp)
        return;

    now = now_ms();
    if (now - g_last_ms < METRICS_INTERVAL_MS)
        return;

    cap        = load(&g_m.cap);
    enc_pkt    = load(&g_m.enc_pkt);
    enc_bytes  = load(&g_m.enc_bytes);
    enq        = load(&g_m.enq);
    sent       = load(&g_m.sent);
    sent_bytes = load(&g_m.sent_bytes);
    dfull      = load(&g_m.drop_full);
    dnoc       = load(&g_m.drop_noconsumer);
    didr       = load(&g_m.drop_wait_idr);

    sec = (double)(now - g_last_ms) / 1000.0;
    if (sec <= 0.0)
        sec = 1.0;

    enc_kbps  = (double)(enc_bytes - g_prev_enc_bytes) * 8.0 / sec / 1000.0;
    sent_kbps = (double)(sent_bytes - g_prev_sent_bytes) * 8.0 / sec / 1000.0;
    cap_fps   = (double)(cap - g_prev_cap) / sec;
    enc_fps   = (double)(enc_pkt - g_prev_enc_pkt) / sec;
    sent_fps  = (double)(sent - g_prev_sent) / sec;

    pthread_mutex_lock(&g_rate_lock);
    g_last_enc_kbps  = enc_kbps;
    g_last_sent_kbps = sent_kbps;
    g_last_cap_fps   = cap_fps;
    g_last_enc_fps   = enc_fps;
    g_last_sent_fps  = sent_fps;
    pthread_mutex_unlock(&g_rate_lock);

    fprintf(g_fp,
            "%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%d,"
            "%.1f,%.1f,%.2f,%.2f,%.2f\n",
            (unsigned long long)(now - g_start_ms),
            (unsigned long long)(cap - g_prev_cap),
            (unsigned long long)(enc_pkt - g_prev_enc_pkt),
            (unsigned long long)(enq - g_prev_enq),
            (unsigned long long)(sent - g_prev_sent),
            (unsigned long long)(dfull - g_prev_drop_full),
            (unsigned long long)(dnoc - g_prev_drop_noconsumer),
            (unsigned long long)(didr - g_prev_drop_wait_idr),
            queue_depth,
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
    g_last_ms = now;
}
