#include <stdio.h>
#include <string.h>

#include "overlay_manager.h"

static OverlayDevice *g_overlay_devs = NULL;
static OverlayDevice *g_overlay_dev = NULL;

void overlay_register(OverlayDevice *dev)
{
    OverlayDevice *p;

    if (!dev)
        return;
    for (p = g_overlay_devs; p; p = p->next)
        if (p == dev)
            return;
    dev->next = g_overlay_devs;
    g_overlay_devs = dev;
}

OverlayDevice *overlay_select(const char *name)
{
    OverlayDevice *p = g_overlay_devs;

    if (!name)
        return NULL;
    while (p) {
        if (p->name && !strcmp(p->name, name))
            return p;
        p = p->next;
    }
    return NULL;
}

int overlay_system_init(int w, int h, int hor_stride, int ver_stride)
{
    extern OverlayDevice mpp_overlay_dev;

    overlay_register(&mpp_overlay_dev);
    g_overlay_dev = overlay_select("mpp_osd");
    if (!g_overlay_dev || !g_overlay_dev->ops ||
        !g_overlay_dev->ops->init) {
        fprintf(stderr, "overlay: mpp_osd not found\n");
        return -1;
    }
    if (g_overlay_dev->ops->init(g_overlay_dev, w, h,
                                 hor_stride, ver_stride) < 0) {
        fprintf(stderr, "overlay: init failed\n");
        g_overlay_dev = NULL;
        return -1;
    }
    printf("overlay: MPP OSD ready\n");
    return 0;
}

void *overlay_ptr(void)
{
    if (!g_overlay_dev || !g_overlay_dev->ops || !g_overlay_dev->ops->ptr)
        return NULL;
    return g_overlay_dev->ops->ptr(g_overlay_dev);
}

void *overlay_osd_data(void)
{
    if (!g_overlay_dev || !g_overlay_dev->ops ||
        !g_overlay_dev->ops->osd_data)
        return NULL;
    return g_overlay_dev->ops->osd_data(g_overlay_dev);
}

void *overlay_plt_cfg(void)
{
    if (!g_overlay_dev || !g_overlay_dev->ops ||
        !g_overlay_dev->ops->plt_cfg)
        return NULL;
    return g_overlay_dev->ops->plt_cfg(g_overlay_dev);
}

int overlay_draw(const InferResult *result)
{
    if (!g_overlay_dev || !g_overlay_dev->ops || !g_overlay_dev->ops->draw)
        return -1;
    return g_overlay_dev->ops->draw(g_overlay_dev, result);
}

void overlay_system_deinit(void)
{
    if (g_overlay_dev && g_overlay_dev->ops &&
        g_overlay_dev->ops->destroy)
        g_overlay_dev->ops->destroy(g_overlay_dev);
    g_overlay_dev = NULL;
    g_overlay_devs = NULL;
}
