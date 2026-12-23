#include <stdio.h>
#include <string.h>

#include "image_proc_manager.h"

static ImageProcDevice *g_image_proc_devs = NULL;
static ImageProcDevice *g_image_proc_dev = NULL;

void image_proc_register(ImageProcDevice *dev)
{
    ImageProcDevice *p;

    if (!dev)
        return;
    for (p = g_image_proc_devs; p; p = p->next)
        if (p == dev)
            return;
    dev->next = g_image_proc_devs;
    g_image_proc_devs = dev;
}

ImageProcDevice *image_proc_select(const char *name)
{
    ImageProcDevice *p = g_image_proc_devs;

    if (!name)
        return NULL;
    while (p) {
        if (p->name && !strcmp(p->name, name))
            return p;
        p = p->next;
    }
    return NULL;
}

int image_proc_system_init(void)
{
    extern ImageProcDevice rga_image_proc_dev;

    image_proc_register(&rga_image_proc_dev);
    g_image_proc_dev = image_proc_select("rga");
    if (!g_image_proc_dev || !g_image_proc_dev->ops ||
        !g_image_proc_dev->ops->init) {
        fprintf(stderr, "image_proc: rga device not found\n");
        return -1;
    }
    if (g_image_proc_dev->ops->init(g_image_proc_dev) < 0) {
        fprintf(stderr, "image_proc: init failed\n");
        g_image_proc_dev = NULL;
        return -1;
    }
    printf("image_proc: %s\n", g_image_proc_dev->name);
    return 0;
}

int image_proc_letterbox(const VideoFrame *src,
                         int dst_fd, void *dst_addr,
                         int dst_w, int dst_h, int dst_stride,
                         ImageTransform *transform)
{
    if (!g_image_proc_dev || !g_image_proc_dev->ops ||
        !g_image_proc_dev->ops->letterbox)
        return -1;
    return g_image_proc_dev->ops->letterbox(g_image_proc_dev, src,
                                            dst_fd, dst_addr,
                                            dst_w, dst_h, dst_stride,
                                            transform);
}

int image_proc_copy_nv12(const VideoFrame *src,
                         int dst_fd, void *dst_addr,
                         int dst_w, int dst_h, int dst_stride)
{
    if (!g_image_proc_dev || !g_image_proc_dev->ops ||
        !g_image_proc_dev->ops->copy_nv12)
        return -1;
    return g_image_proc_dev->ops->copy_nv12(g_image_proc_dev, src,
                                            dst_fd, dst_addr,
                                            dst_w, dst_h, dst_stride);
}

void image_proc_system_deinit(void)
{
    if (g_image_proc_dev && g_image_proc_dev->ops &&
        g_image_proc_dev->ops->destroy)
        g_image_proc_dev->ops->destroy(g_image_proc_dev);
    g_image_proc_dev = NULL;
    g_image_proc_devs = NULL;
}
