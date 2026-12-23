#include <stdio.h>
#include <stdint.h>
#include <string.h>

#include "video_capture_manager.h"

static PVideoDevice g_p_video_devs = NULL;
static PVideoDevice g_p_default_dev[DEVICE_COUNT] = { NULL };

/* 注册设备：同一个对象重复注册直接返回，避免 next 指向自己形成环 */
void video_register(PVideoDevice p_dev)
{
    PVideoDevice p_tmp;

    if (!p_dev)
        return;

    for (p_tmp = g_p_video_devs; p_tmp; p_tmp = p_tmp->next)
        if (p_tmp == p_dev)
            return;

    p_dev->next = g_p_video_devs;
    g_p_video_devs = p_dev;
}

PVideoDevice video_dev_select(const char *name)
{
    PVideoDevice p_tmp = g_p_video_devs;

    if (!name)
        return NULL;

    while (p_tmp)
    {
        if (p_tmp->name && !strcmp(name, p_tmp->name))
            return p_tmp;
        p_tmp = p_tmp->next;
    }
    return NULL;
}

/* 统一检查：index 越界或该槽位未初始化都返回 0 */
static int video_index_ok(enum device_index index)
{
    if (index < 0 || index >= DEVICE_COUNT)
    {
        fprintf(stderr, "invalid device index: %d\n", (int)index);
        return 0;
    }
    if (!g_p_default_dev[index])
    {
        fprintf(stderr, "device %d not initialized\n", (int)index);
        return 0;
    }
    return 1;
}

int video_capture_system_init(int w,int h)
{
    int ret;
    PVideoDevice p_dev;
    extern VideoDevice v4l2_capture_dev;

    video_register(&v4l2_capture_dev);

    p_dev = video_dev_select("csi_camera");
    if (!p_dev)
    {
        fprintf(stderr, "camera \"csi_camera\" not found\n");
        return -1;
    }
    g_p_default_dev[CAMERA_A] = p_dev;

    ret = p_dev->init(p_dev, "/dev/video0", w, h, VIDEO_PIXFMT_NV12);
    if (ret < 0)
    {
        fprintf(stderr, "camera init failed\n");
        g_p_default_dev[CAMERA_A] = NULL;
        return -1;
    }
    return 0;
}

int video_capture_start(enum device_index index)
{
    if (!video_index_ok(index))
        return -1;
    return g_p_default_dev[index]->start(g_p_default_dev[index]) < 0 ? -1 : 0;
}

int video_capture(enum device_index index, VideoFrame *frame)
{
    if (!video_index_ok(index) || !frame)
        return -1;
    return g_p_default_dev[index]->capture(g_p_default_dev[index], frame);
}

int video_release(enum device_index index, const VideoFrame *frame)
{
    if (!video_index_ok(index) || !frame)
        return -1;
    return g_p_default_dev[index]->release(g_p_default_dev[index], frame) < 0 ? -1 : 0;
}

int video_capture_stop(enum device_index index)
{
    if (!video_index_ok(index))
        return -1;
    return g_p_default_dev[index]->stop(g_p_default_dev[index]) < 0 ? -1 : 0;
}

void video_capture_end(enum device_index index)
{
    if (!video_index_ok(index))
        return;

    /* 顺序不能反：先停流，再释放缓冲区、关 fd */
    g_p_default_dev[index]->stop(g_p_default_dev[index]);
    g_p_default_dev[index]->close(g_p_default_dev[index]);
}
