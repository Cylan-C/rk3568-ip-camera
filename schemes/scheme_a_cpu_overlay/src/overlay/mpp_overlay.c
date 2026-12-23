#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <linux/dma-buf.h>

#include "overlay_manager.h"

#define MODULE_TAG "overlay"

#include <mpp_buffer.h>

typedef struct
{
    MppBufferGroup group;
    MppBuffer      buffer;
    int            fd;
    unsigned char *ptr;
    size_t         size;
    int            width;
    int            height;
    int            hor_stride;
    int            ver_stride;
} MppOverlay;

static MppOverlay g_overlay;

static void dma_sync(int fd, unsigned long flags)
{
#ifdef DMA_BUF_IOCTL_SYNC
    struct dma_buf_sync sync;
    memset(&sync, 0, sizeof(sync));
    sync.flags = flags;
    ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
#else
    (void)fd;
    (void)flags;
#endif
}

static void draw_hline(unsigned char *y, unsigned char *uv,
                       int stride, int h, int x1, int x2, int yy)
{
    if (yy < 0 || yy >= h || x2 < x1)
        return;
    if (x1 < 0) x1 = 0;
    if (x2 < 0) return;
    if (x2 >= stride) x2 = stride - 1;

    for (int x = x1; x <= x2; ++x)
        y[(size_t)yy * stride + x] = 150;

    int ux1 = x1 & ~1;
    int ux2 = x2 & ~1;
    for (int x = ux1; x <= ux2; x += 2) {
        size_t off = (size_t)(yy / 2) * stride + x;
        uv[off] = 44;
        uv[off + 1] = 21;
    }
}

static void draw_vline(unsigned char *y, unsigned char *uv,
                       int stride, int h, int xx, int y1, int y2)
{
    if (xx < 0 || xx >= stride || y2 < y1)
        return;
    if (y1 < 0) y1 = 0;
    if (y2 < 0) return;
    if (y2 >= h) y2 = h - 1;

    int ux = xx & ~1;
    for (int yy = y1; yy <= y2; ++yy) {
        y[(size_t)yy * stride + xx] = 150;
        size_t off = (size_t)(yy / 2) * stride + ux;
        uv[off] = 44;
        uv[off + 1] = 21;
    }
}

static int overlay_init(OverlayDevice *self, int w, int h,
                        int hor_stride, int ver_stride)
{
    MppOverlay *o = (MppOverlay *)self->priv;
    size_t size;

    memset(o, 0, sizeof(*o));
    o->fd = -1;
    o->width = w;
    o->height = h;
    o->hor_stride = hor_stride > 0 ? hor_stride : w;
    o->ver_stride = ver_stride > 0 ? ver_stride : h;
    o->size = (size_t)o->hor_stride * o->ver_stride * 3 / 2;

    if (mpp_buffer_group_get_internal(&o->group, MPP_BUFFER_TYPE_DRM) != MPP_OK) {
        fprintf(stderr, "overlay: buffer group failed\n");
        return -1;
    }
    if (mpp_buffer_get(o->group, &o->buffer, o->size) != MPP_OK ||
        !o->buffer) {
        fprintf(stderr, "overlay: buffer alloc failed (%zu)\n", o->size);
        mpp_buffer_group_put(o->group);
        o->group = NULL;
        return -1;
    }

    o->fd = mpp_buffer_get_fd(o->buffer);
    o->ptr = (unsigned char *)mpp_buffer_get_ptr(o->buffer);
    if (o->fd < 0 || !o->ptr) {
        fprintf(stderr, "overlay: fd/ptr invalid (fd=%d ptr=%p)\n",
                o->fd, o->ptr);
        mpp_buffer_put(o->buffer);
        o->buffer = NULL;
        mpp_buffer_group_put(o->group);
        o->group = NULL;
        return -1;
    }

    memset(o->ptr, 0, o->size);
    dma_sync(o->fd, DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE);
    memset(o->ptr, 114, o->size);
    dma_sync(o->fd, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);

    printf("overlay: %dx%d, stride=%dx%d, fd=%d, ptr=%p\n",
           w, h, o->hor_stride, o->ver_stride, o->fd, o->ptr);
    return 0;
}

static int overlay_get_fd(OverlayDevice *self)
{
    MppOverlay *o = (MppOverlay *)self->priv;
    return o ? o->fd : -1;
}

static void *overlay_get_ptr(OverlayDevice *self)
{
    MppOverlay *o = (MppOverlay *)self->priv;
    return o ? o->ptr : NULL;
}

static int overlay_draw_impl(OverlayDevice *self, const InferResult *result)
{
    MppOverlay *o = (MppOverlay *)self->priv;
    unsigned char *y;
    unsigned char *uv;
    int n;

    if (!o || !o->ptr || !result || result->count <= 0)
        return 0;

    n = result->count;
    if (n > INFER_MAX_DETECTIONS)
        n = INFER_MAX_DETECTIONS;

    y = o->ptr;
    uv = o->ptr + (size_t)o->hor_stride * o->ver_stride;

    dma_sync(o->fd, DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE);

    for (int i = 0; i < n; ++i) {
        const InferBox *b = &result->boxes[i];
        int x1 = (int)b->x1;
        int y1 = (int)b->y1;
        int x2 = (int)b->x2;
        int y2 = (int)b->y2;

        if (x1 < 0) x1 = 0;
        if (y1 < 0) y1 = 0;
        if (x2 >= o->width) x2 = o->width - 1;
        if (y2 >= o->height) y2 = o->height - 1;
        if (x1 >= x2 || y1 >= y2)
            continue;

        draw_hline(y, uv, o->hor_stride, o->height, x1, x2, y1);
        draw_hline(y, uv, o->hor_stride, o->height, x1, x2, y1 + 1);
        draw_hline(y, uv, o->hor_stride, o->height, x1, x2, y2);
        draw_hline(y, uv, o->hor_stride, o->height, x1, x2, y2 - 1);
        draw_vline(y, uv, o->hor_stride, o->height, x1, y1, y2);
        draw_vline(y, uv, o->hor_stride, o->height, x1 + 1, y1, y2);
        draw_vline(y, uv, o->hor_stride, o->height, x2, y1, y2);
        draw_vline(y, uv, o->hor_stride, o->height, x2 - 1, y1, y2);
    }

    dma_sync(o->fd, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    return 0;
}

static void overlay_destroy(OverlayDevice *self)
{
    MppOverlay *o = (MppOverlay *)self->priv;

    if (!o)
        return;
    if (o->buffer) {
        mpp_buffer_put(o->buffer);
        o->buffer = NULL;
    }
    if (o->group) {
        mpp_buffer_group_put(o->group);
        o->group = NULL;
    }
    o->ptr = NULL;
    o->fd = -1;
}

static const OverlayOps g_overlay_ops = {
    overlay_init,
    overlay_get_fd,
    overlay_get_ptr,
    overlay_draw_impl,
    overlay_destroy,
};

OverlayDevice mpp_overlay_dev = {
    "mpp_nv12",
    &g_overlay_ops,
    &g_overlay,
    NULL,
};
