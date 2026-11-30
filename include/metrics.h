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
    int      queue_depth;
    uint64_t uptime_ms;

    double   enc_kbps;
    double   sent_kbps;
    double   cap_fps;
    double   enc_fps;
    double   sent_fps;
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

void metrics_tick(int queue_depth);

/* 供 HTTP /metrics 使用 */
void metrics_snapshot(MetricsSnapshot *out);
int  metrics_format_json(char *buf, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* _METRICS_H */
