#ifndef _VIDEO_CAPTURE_MANAGER_H
#define _VIDEO_CAPTURE_MANAGER_H

#include <stdio.h>
#include <stdint.h>

#include "frame.h"

#define MAX_BUF_COUNT 4
#define DEVICE_COUNT  1

enum device_index {
    CAMERA_A,
};

/*
 * 采集设备接口。
 * capture：取一帧，填 VideoFrame，返回 1=有帧 0=超时 -1=错误（此时 buffer 仍归调用方）
 * release：把 frame->index 对应的 buffer 还给驱动
 */
typedef struct VideoDevice
{
    char *name;
    void *p_priv;
    int  (*init)(struct VideoDevice *self, const char *dev_name,
                 int w, int h, uint32_t pixfmt);
    void (*to_enum)(struct VideoDevice *self);
    int  (*start)(struct VideoDevice *self);
    int  (*capture)(struct VideoDevice *self, VideoFrame *frame);
    int  (*release)(struct VideoDevice *self, const VideoFrame *frame);
    int  (*stop)(struct VideoDevice *self);
    void (*close)(struct VideoDevice *self);
    struct VideoDevice *next;
} VideoDevice, *PVideoDevice;

int  video_capture_system_init(int w,int h);
int  video_capture_start(enum device_index index);
int  video_capture(enum device_index index, VideoFrame *frame);
int  video_release(enum device_index index, const VideoFrame *frame);
int  video_capture_stop(enum device_index index);
void video_capture_end(enum device_index index);

#endif // !_VIDEO_CAPTURE_MANAGER_H
