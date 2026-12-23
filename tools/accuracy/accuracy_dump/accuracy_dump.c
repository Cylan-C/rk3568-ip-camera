/*
 * 11_accuracy_test / accuracy_dump
 *
 * 用途：
 *   V4L2 采集 → RGA letterbox → RKNN 检测
 *   每 stride 帧处理一次，保存：
 *     images/frame_xxxx.jpg       原始 1280x720 源帧（保持原样）
 *     overlay/frame_xxxx.jpg      原始帧 + 检测框，供标注时参考
 *     preds/frame_xxxx.txt        x1 y1 x2 y2 score（源图像素坐标）
 *     meta.csv                    frame_id / pts_us / 文件 / 预测数量 / infer_ms
 *
 * 不使用 MPP、live555、OSD、overlay；只复用 10 项目的
 * V4L2 / RGA / RKNN 检测模块，保证与部署检测链路一致。
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <time.h>
#include <errno.h>
#include <sys/stat.h>

#include "video_capture_manager.h"
#include "image_proc_manager.h"
#include "infer_manager.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#define IMG_W 1280
#define IMG_H 720
#define MODEL_DEFAULT "../../../models/yolov8n_rga.rknn"
#define OUT_DEFAULT   "./accuracy_data"

static int64_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000LL + ts.tv_nsec / 1000LL;
}

static unsigned char clamp_u8(int v)
{
    if (v < 0) return 0;
    if (v > 255) return 255;
    return (unsigned char)v;
}

/* NV12 source -> packed RGB（只用于保存原始帧；检测仍由 RGA 做） */
static int nv12_to_rgb(const VideoFrame *src, unsigned char *rgb)
{
    const unsigned char *y_plane = src->data;
    const unsigned char *uv_plane = src->data +
        (size_t)src->hor_stride * src->ver_stride;
    int w = src->width;
    int h = src->height;

    if (!y_plane || !uv_plane)
        return -1;

    for (int y = 0; y < h; ++y) {
        unsigned char *row = rgb + (size_t)y * w * 3;
        for (int x = 0; x < w; ++x) {
            int Y = y_plane[(size_t)y * src->hor_stride + x];
            int U = uv_plane[(size_t)(y / 2) * src->hor_stride + (x / 2) * 2];
            int V = uv_plane[(size_t)(y / 2) * src->hor_stride + (x / 2) * 2 + 1];
            int c = Y - 16;
            int d = U - 128;
            int e = V - 128;
            unsigned char *p = row + (size_t)x * 3;
            p[0] = clamp_u8((298 * c + 409 * e + 128) >> 8);
            p[1] = clamp_u8((298 * c - 100 * d - 208 * e + 128) >> 8);
            p[2] = clamp_u8((298 * c + 516 * d + 128) >> 8);
        }
    }
    return 0;
}

static int mkdir_one(const char *path)
{
    if (mkdir(path, 0755) < 0 && errno != EEXIST) {
        fprintf(stderr, "mkdir %s failed: %s\n", path, strerror(errno));
        return -1;
    }
    return 0;
}

/* 在 RGB 缓冲上画一个矩形框，供人工标注参考；原始帧另存，不受影响 */
static void draw_rect_rgb(unsigned char *rgb, int w, int h,
                          float fx1, float fy1, float fx2, float fy2,
                          int r, int g, int b, int thick)
{
    int x1 = (int)(fx1 + 0.5f);
    int y1 = (int)(fy1 + 0.5f);
    int x2 = (int)(fx2 + 0.5f);
    int y2 = (int)(fy2 + 0.5f);

    if (x1 > x2) { int t = x1; x1 = x2; x2 = t; }
    if (y1 > y2) { int t = y1; y1 = y2; y2 = t; }
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 >= w) x2 = w - 1;
    if (y2 >= h) y2 = h - 1;
    if (x1 > x2 || y1 > y2)
        return;

    if (thick < 1) thick = 1;

    for (int t = 0; t < thick; ++t) {
        int yy1 = y1 + t, yy2 = y2 - t;
        if (yy1 <= y2) {
            for (int x = x1; x <= x2; ++x) {
                unsigned char *p = rgb + ((size_t)yy1 * w + x) * 3;
                if (yy1 < h) { p[0] = r; p[1] = g; p[2] = b; }
            }
        }
        if (yy2 >= y1) {
            for (int x = x1; x <= x2; ++x) {
                unsigned char *p = rgb + ((size_t)yy2 * w + x) * 3;
                if (yy2 < h) { p[0] = r; p[1] = g; p[2] = b; }
            }
        }

        int xx1 = x1 + t, xx2 = x2 - t;
        for (int y = y1; y <= y2; ++y) {
            if (xx1 <= x2 && xx1 < w) {
                unsigned char *p = rgb + ((size_t)y * w + xx1) * 3;
                p[0] = r; p[1] = g; p[2] = b;
            }
            if (xx2 >= x1 && xx2 >= 0 && xx2 < w) {
                unsigned char *p = rgb + ((size_t)y * w + xx2) * 3;
                p[0] = r; p[1] = g; p[2] = b;
            }
        }
    }
}

int main(int argc, char **argv)
{
    const char *model = MODEL_DEFAULT;
    const char *out = OUT_DEFAULT;
    int frames = 60;
    int stride = 3;

    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--model") && i + 1 < argc) model = argv[++i];
        else if (!strcmp(argv[i], "--out") && i + 1 < argc) out = argv[++i];
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--stride") && i + 1 < argc) stride = atoi(argv[++i]);
        else {
            fprintf(stderr, "usage: %s [--model path] [--out dir] [--frames N] [--stride N]\n", argv[0]);
            return 1;
        }
    }
    if (frames <= 0 || stride <= 0) {
        fprintf(stderr, "frames/stride must > 0\n");
        return 1;
    }

    char image_dir[1024], overlay_dir[1024], pred_dir[1024], meta_path[1024];
    snprintf(image_dir, sizeof(image_dir), "%s/images", out);
    snprintf(overlay_dir, sizeof(overlay_dir), "%s/overlay", out);
    snprintf(pred_dir, sizeof(pred_dir), "%s/preds", out);
    snprintf(meta_path, sizeof(meta_path), "%s/meta.csv", out);
    if (mkdir_one(out) < 0 || mkdir_one(image_dir) < 0 ||
        mkdir_one(overlay_dir) < 0 || mkdir_one(pred_dir) < 0)
        return 1;

    FILE *meta = fopen(meta_path, "w");
    if (!meta) {
        perror("meta.csv");
        return 1;
    }
    fprintf(meta, "frame_id,pts_us,image,pred_count,infer_ms\n");

    unsigned char *rgb = (unsigned char *)malloc((size_t)IMG_W * IMG_H * 3);
    if (!rgb) {
        fprintf(stderr, "malloc rgb failed\n");
        fclose(meta);
        return 1;
    }

    int video_inited = 0, video_started = 0;
    int image_inited = 0, infer_inited = 0;
    InferDevice *infer = NULL;
    int ret = 1;

    if (video_capture_system_init(IMG_W, IMG_H) < 0) {
        fprintf(stderr, "video_capture_system_init failed\n");
        goto done;
    }
    video_inited = 1;

    if (image_proc_system_init() < 0) {
        fprintf(stderr, "image_proc_system_init failed\n");
        goto done;
    }
    image_inited = 1;

    if (infer_system_init() < 0) {
        fprintf(stderr, "infer_system_init failed\n");
        goto done;
    }
    infer_inited = 1;
    infer = infer_select("yolov8");
    if (!infer || !infer->ops || !infer->ops->init ||
        infer->ops->init(infer, model, 0.35f, 0.45f) < 0) {
        fprintf(stderr, "infer init failed: %s\n", model);
        goto done;
    }

    if (video_capture_start(CAMERA_A) < 0) {
        fprintf(stderr, "video_capture_start failed\n");
        goto done;
    }
    video_started = 1;

    printf("accuracy_dump: %dx%d, frames=%d, stride=%d, model=%s\n",
           IMG_W, IMG_H, frames, stride, model);
    printf("output: %s\n", out);

    int seq = 0;
    int saved = 0;
    int timeouts = 0;

    while (saved < frames) {
        VideoFrame frame;
        memset(&frame, 0, sizeof(frame));

        int got = video_capture(CAMERA_A, &frame);
        if (got == 0) {
            if (++timeouts > 30) {
                fprintf(stderr, "too many capture timeouts\n");
                break;
            }
            continue;
        }
        timeouts = 0;
        if (got < 0) {
            fprintf(stderr, "capture fatal\n");
            break;
        }

        seq++;
        frame.frame_id = (uint64_t)seq;
        frame.pts_us = now_us();

        if ((seq % stride) != 0) {
            video_release(CAMERA_A, &frame);
            continue;
        }

        InferResult result;
        memset(&result, 0, sizeof(result));
        int64_t t0 = now_us();

        int dst_w = infer->ops->input_width(infer);
        int dst_h = infer->ops->input_height(infer);
        int dst_stride = infer->ops->input_stride(infer);
        int dst_fd = infer->ops->input_fd(infer);
        void *dst_addr = (void *)infer->ops->input_rgb(infer);
        ImageTransform tf;

        if (image_proc_letterbox(&frame, dst_fd, dst_addr,
                                 dst_w, dst_h, dst_stride, &tf) < 0 ||
            infer->ops->run(infer) < 0 ||
            infer->ops->get_result(infer, &result) < 0) {
            fprintf(stderr, "inference failed at frame %d\n", seq);
            video_release(CAMERA_A, &frame);
            break;
        }

        result.infer_ms = (double)(now_us() - t0) / 1000.0;

        /* RKNN 输出框是 640x640 模型输入坐标；存盘前映射回 1280x720 源图坐标 */
        for (int bi = 0; bi < result.count; ++bi) {
            InferBox *b = &result.boxes[bi];
            b->x1 = (b->x1 - tf.pad_x) / tf.scale;
            b->y1 = (b->y1 - tf.pad_y) / tf.scale;
            b->x2 = (b->x2 - tf.pad_x) / tf.scale;
            b->y2 = (b->y2 - tf.pad_y) / tf.scale;
            if (b->x1 < 0) b->x1 = 0;
            if (b->y1 < 0) b->y1 = 0;
            if (b->x2 >= IMG_W) b->x2 = IMG_W - 1;
            if (b->y2 >= IMG_H) b->y2 = IMG_H - 1;
        }

        char stem[64];
        snprintf(stem, sizeof(stem), "frame_%06d", seq);

        char image_path[1200], overlay_path[1200], pred_path[1200];
        snprintf(image_path, sizeof(image_path), "%s/%s.jpg", image_dir, stem);
        snprintf(overlay_path, sizeof(overlay_path), "%s/%s.jpg", overlay_dir, stem);
        snprintf(pred_path, sizeof(pred_path), "%s/%s.txt", pred_dir, stem);

        if (frame.data && nv12_to_rgb(&frame, rgb) == 0) {
            /* 原始帧先保存，保持不画框 */
            stbi_write_jpg(image_path, IMG_W, IMG_H, 3, rgb, 95);

            /* 再在同一份 RGB 上画检测框，保存 overlay 供人工标注参考 */
            for (int bi = 0; bi < result.count; ++bi) {
                const InferBox *b = &result.boxes[bi];
                draw_rect_rgb(rgb, IMG_W, IMG_H,
                              b->x1, b->y1, b->x2, b->y2,
                              0, 255, 0, 2);
            }
            stbi_write_jpg(overlay_path, IMG_W, IMG_H, 3, rgb, 95);
        } else {
            fprintf(stderr, "cannot save source/overlay image at %d\n", seq);
        }

        FILE *pf = fopen(pred_path, "w");
        if (pf) {
            int n = result.count;
            if (n > INFER_MAX_DETECTIONS)
                n = INFER_MAX_DETECTIONS;
            for (int i = 0; i < n; ++i) {
                const InferBox *b = &result.boxes[i];
                fprintf(pf, "%.6f %.6f %.6f %.6f %.6f\n",
                        b->x1, b->y1, b->x2, b->y2, b->score);
            }
            fclose(pf);
        }

        fprintf(meta, "%llu,%lld,%s.jpg,%d,%.3f\n",
                (unsigned long long)frame.frame_id,
                (long long)frame.pts_us,
                stem, result.count, result.infer_ms);
        fflush(meta);

        video_release(CAMERA_A, &frame);
        saved++;

        if ((saved % 10) == 0 || saved == frames) {
            printf("[%d/%d] frame=%llu boxes=%d infer=%.2fms\n",
                   saved, frames,
                   (unsigned long long)frame.frame_id,
                   result.count, result.infer_ms);
        }
    }

    printf("saved %d frames to %s\n", saved, out);
    ret = (saved == frames) ? 0 : 1;

done:
    if (video_inited && video_started)
        video_capture_end(CAMERA_A);
    else if (video_inited)
        video_capture_stop(CAMERA_A);

    if (infer && infer->ops && infer->ops->destroy)
        infer->ops->destroy(infer);
    if (infer_inited)
        infer_system_deinit();
    if (image_inited)
        image_proc_system_deinit();

    free(rgb);
    if (meta)
        fclose(meta);
    return ret;
}
