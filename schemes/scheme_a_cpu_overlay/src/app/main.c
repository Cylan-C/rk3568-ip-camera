/*
 * main.c —— 采集 + 编码 + RTSP 推流 + AI overlay + /metrics
 *
 * 主线程只调用 manager：
 *   config_load_default()
 *   metrics_init()
 *   pipeline_system_init()
 *   pipeline_start()
 *   pipeline_stop()
 *
 * V4L2 / MPP / RKNN / RGA / live555 的设备对象全部封装在各自 manager 里。
 */
#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
#include <unistd.h>

#include "config.h"
#include "pipeline_manager.h"
#include "metrics.h"
#include "http_metrics.h"

static volatile sig_atomic_t g_exit_flag = 0;

static void sigint_handler(int sig)
{
    (void)sig;
    g_exit_flag = 1;
}

int main(void)
{
    AppConfig cfg;
    int exit_code = 0;

    signal(SIGINT, sigint_handler);
    signal(SIGTERM, sigint_handler);

    if (config_load_default(&cfg) < 0) {
        fprintf(stderr, "config load failed\n");
        return 1;
    }

    metrics_init();

    if (pipeline_system_init(&cfg) < 0) {
        fprintf(stderr, "pipeline init failed\n");
        pipeline_stop();
        metrics_close();
        return 1;
    }

    if (http_metrics_start(cfg.metrics_port) < 0)
        fprintf(stderr, "http metrics start failed (port %d)\n",
                cfg.metrics_port);

    if (pipeline_start() < 0) {
        fprintf(stderr, "pipeline start failed\n");
        http_metrics_stop();
        pipeline_stop();
        metrics_close();
        return 1;
    }

    printf("start: capture -> encode -> rtsp://<board-ip>:%d/%s\n",
           cfg.rtsp_port, cfg.stream_name);
    printf("metrics: http://<board-ip>:%d/metrics\n", cfg.metrics_port);

    while (!g_exit_flag)
        sleep(1);

    http_metrics_stop();
    pipeline_stop();
    metrics_close();
    printf("done\n");
    return exit_code;
}
