#ifndef _METRICS_H
#define _METRICS_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MetricsSnapshot
{
    uint64_t cap;
    uint64_t enc_pkt;
    uint64_t enc_bytes;
    uint64_t enq;
    uint64_t sent;
    uint64_t sent_bytes;
    uint64_t drop_full;
    uint64_t drop_noconsumer;
    uint64_t drop_wait_idr;

    /* pipeline / AI */
    uint64_t detect;
    uint64_t detect_fail;
    uint64_t detect_replace;
    uint64_t encode_drop;
    uint64_t v4l2_timeout;
    uint64_t rtsp_clients;

    int      queue_depth;       /* live555 NAL queue */
    int      enc_q_depth;
    int      detect_pending;
    int      release_pending;
    uint64_t uptime_ms;

    /* rates */
    double   enc_kbps;
    double   sent_kbps;
    double   cap_fps;
    double   enc_fps;
    double   sent_fps;
    double   detect_fps;

    /* AI timing (ms) */
    double   infer_ms_last;
    double   infer_ms_avg;
    double   infer_ms_max;
    double   preprocess_ms_avg;
    double   copy_ms_avg;
    double   overlay_lag_ms_last;
    double   overlay_lag_ms_avg;
    double   overlay_lag_ms_max;

    /* system */
    double   cpu_pct;
    uint64_t rss_kb;
    uint64_t fd_count;
    int      temp_mc;           /* 毫摄氏度；-1=不可用 */
    int      npu_load;           /* 百分比；-1=不可用 */
} MetricsSnapshot;

void metrics_init(void);
void metrics_close(void);

void metrics_cap(void);
void metrics_enc_pkt(size_t bytes);
void metrics_enq(size_t bytes);
void metrics_sent(size_t bytes);
void metrics_drop_full(void);
void metrics_drop_noconsumer(void);
void metrics_drop_wait_idr(void);

/* AI / pipeline */
void metrics_detect(int boxes, double infer_ms, double preprocess_ms);
void metrics_detect_fail(void);
void metrics_detect_replace(void);
void metrics_encode_drop(void);
void metrics_v4l2_timeout(void);
void metrics_copy(double ms);
void metrics_overlay_lag(double ms);
void metrics_rtsp_client_inc(void);
void metrics_rtsp_client_dec(void);

void metrics_pipeline_state(int enc_q_depth, int detect_pending,
                            int release_pending);

void metrics_tick(int queue_depth);

/* 供 HTTP /metrics 使用 */
void metrics_snapshot(MetricsSnapshot *out);
int  metrics_format_json(char *buf, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* _METRICS_H */
