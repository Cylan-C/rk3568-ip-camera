#ifndef _HTTP_METRICS_H
#define _HTTP_METRICS_H

#ifdef __cplusplus
extern "C" {
#endif

int  http_metrics_start(int port);
void http_metrics_stop(void);

#ifdef __cplusplus
}
#endif

#endif /* _HTTP_METRICS_H */
