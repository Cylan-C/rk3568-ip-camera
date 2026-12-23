#ifndef _VIDEO_FRAME_H
#define _VIDEO_FRAME_H

#include <stdint.h>
#include <stddef.h>

/*
 * 与采集方式无关的一帧描述。
 * 采集层填好它，编码层只认它，双方都不需要知道对方的实现。
 */
typedef struct VideoFrame
{
    int      fd;          /* dmabuf fd（零拷贝用） */
    size_t   size;        /* 缓冲区长度（import 时用） */
    int      index;       /* 采集 buffer 下标，归还时用 */
    int      width;       /* 图像宽 */
    int      height;      /* 图像高 */
    int      hor_stride;  /* 每行字节跨度 */
    int      ver_stride;  /* 每平面实际行数 */
    uint32_t format;      /* 像素格式，见下面宏 */
    int64_t  pts;         /* 时间戳（采集层填帧序号/微秒） */

    uint64_t frame_id;    /* 全链路帧号，AI 结果对齐用 */
    int64_t  pts_us;      /* CLOCK_MONOTONIC 微秒 */
    unsigned char *data;  /* 可选 mmap 地址，CPU 兜底用 */
} VideoFrame;

#define VIDEO_FORMAT_NV12   1
#define VIDEO_PIXFMT_NV12   0x3231564E   /* 'NV12'，与 V4L2 fourcc 数值一致 */

#endif /* _VIDEO_FRAME_H */
