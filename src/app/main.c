/*
 * main.c —— 采集 + 编码 + RTSP 推流 + /metrics
 *
 *   V4L2 采集 -> MPP 编码 -> packet 回调 -> live555 推流
 *
 * 用法：
 *   ./rk_cam_rtsp [max_frames]
 *
 * 配置：
 *   RK_CAM_CONFIG=config/rk_cam_rtsp.conf
 */
#include <stdio.h>
#include <stdlib.h>
#include <signal.h>

#include "video_capture_manager.h"
#include "encoder_manager.h"
#include "stream_manager.h"
#include "metrics.h"
#include "http_metrics.h"
#include "config.h"

static volatile sig_atomic_t g_exit_flag = 0;

static void sigint_handler(int sig)
{
    (void)sig;
    g_exit_flag = 1;
}

/* 编码器每产出一段 Annex-B 码流，就交给推流模块 */
static void on_encoded(void *ctx, const uint8_t *data, size_t len, int64_t pts)
{
    (void)ctx;
    stream_push(STREAM_A, data, len, pts);
}

int main(int argc, char **argv)
{
    int max_frames = (argc > 1) ? atoi(argv[1]) : 100000;
    EncoderConfig ecfg;
    StreamConfig scfg;
    AppConfig cfg;
    VideoFrame frame;
    char desc[80];
    int frames = 0;
    int ret;
    int exit_code = 0;      /* 0=正常退出；非 0 让看门狗重启 */

    signal(SIGINT, sigint_handler);

    if (config_load_default(&cfg) < 0)
    {
        fprintf(stderr, "config load failed\n");
        return 1;
    }

    snprintf(desc, sizeof(desc), "RK3568 OV8858 %dx%d@%d",
             cfg.width, cfg.height, cfg.fps);

    /* 1. 推流模块 */
    scfg.rtsp_port  = cfg.rtsp_port;
    scfg.stream_name = cfg.stream_name;
    scfg.description = desc;
    scfg.fps         = cfg.fps;
    scfg.queue_max   = cfg.queue_max;

    if (stream_system_init(&scfg) < 0)
    {
        fprintf(stderr, "stream init failed\n");
        return 1;
    }
    if (stream_start(STREAM_A) < 0)
    {
        fprintf(stderr, "stream start failed\n");
        stream_system_end();
        return 1;
    }

    /* 2. 采集模块 */
    if (video_capture_system_init(cfg.width, cfg.height) < 0)
    {
        fprintf(stderr, "video init failed\n");
        stream_system_end();
        return 1;
    }

    /* 3. 编码模块：输出走回调 */
    ecfg.width      = cfg.width;
    ecfg.height     = cfg.height;
    ecfg.fps        = cfg.fps;
    ecfg.bitrate    = cfg.bitrate;
    ecfg.gop        = cfg.gop;
    ecfg.out_path   = NULL;
    ecfg.on_packet  = on_encoded;
    ecfg.user       = NULL;

    if (encoder_system_init(&ecfg) < 0)
    {
        fprintf(stderr, "encoder init failed\n");
        video_capture_end(CAMERA_A);
        stream_system_end();
        return 1;
    }

    if (video_capture_start(CAMERA_A) < 0)
    {
        fprintf(stderr, "capture start failed\n");
        encoder_system_end();
        video_capture_end(CAMERA_A);
        stream_system_end();
        return 1;
    }

    metrics_init();

    if (http_metrics_start(cfg.metrics_port) < 0)
        fprintf(stderr, "http metrics start failed (port %d)\n", cfg.metrics_port);

    printf("start: capture -> encode -> rtsp://<board-ip>:%d/%s\n",
           scfg.rtsp_port, scfg.stream_name);
    printf("metrics: http://<board-ip>:%d/metrics\n", cfg.metrics_port);

    while (!g_exit_flag && frames < max_frames)
    {
        int q = stream_queue_depth(STREAM_A);
        metrics_tick(q < 0 ? 0 : q);

        ret = video_capture(CAMERA_A, &frame);

        if (ret < 0)
        {
            /* 采集层已尝试 STREAMOFF/ON，仍失败则退出，交给外部看门狗重启 */
            fprintf(stderr, "capture fatal after recovery, exit for watchdog restart\n");
            exit_code = 2;
            break;
        }
        if (ret == 0)
            continue;

        metrics_cap();

        if (encoder_encode(ENCODER_A, &frame) < 0)
        {
            fprintf(stderr, "encode failed, exit loop\n");
            video_release(CAMERA_A, &frame);
            exit_code = 3;
            break;
        }

        video_release(CAMERA_A, &frame);
        frames++;
    }

    http_metrics_stop();
    encoder_system_end();
    video_capture_end(CAMERA_A);
    stream_system_end();
    metrics_close();

    printf("done: %d frames\n", frames);
    return exit_code;
}
