#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <linux/dma-buf.h>

#include "overlay_manager.h"

#define MODULE_TAG "overlay"

#include <mpp_buffer.h>
#include <rk_venc_cmd.h>

typedef struct
{
    MppBufferGroup group;
    MppBuffer      buffer;
    int            fd;
    unsigned char *ptr;
    size_t         size;
    int            width;
    int            height;
    int            mb_w;
    int            mb_h;
    int            osd_stride;

    MppEncOSDPlt     plt;
    MppEncOSDPltCfg  plt_cfg;
    MppEncOSDData    osd_data;

    InferBox last_boxes[INFER_MAX_DETECTIONS];
    int      last_count;
} MppOsd;

static MppOsd g_osd;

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

static void draw_hline(unsigned char *osd, int stride, int h,
                       int x1, int x2, int yy, unsigned char color)
{
    if (yy < 0 || yy >= h || x2 < x1)
        return;
    if (x1 < 0) x1 = 0;
    if (x2 < 0) return;
    if (x2 >= stride) x2 = stride - 1;

    for (int x = x1; x <= x2; ++x)
        osd[(size_t)yy * stride + x] = color;
}

static void draw_vline(unsigned char *osd, int stride, int h,
                       int xx, int y1, int y2, unsigned char color)
{
    if (xx < 0 || xx >= stride || y2 < y1)
        return;
    if (y1 < 0) y1 = 0;
    if (y2 < 0) return;
    if (y2 >= h) y2 = h - 1;

    for (int yy = y1; yy <= y2; ++yy)
        osd[(size_t)yy * stride + xx] = color;
}

static void draw_box(unsigned char *osd, int stride, int w, int h,
                     const InferBox *b, unsigned char color)
{
    int x1 = (int)b->x1;
    int y1 = (int)b->y1;
    int x2 = (int)b->x2;
    int y2 = (int)b->y2;

    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 >= w) x2 = w - 1;
    if (y2 >= h) y2 = h - 1;
    if (x1 >= x2 || y1 >= y2)
        return;

    draw_hline(osd, stride, h, x1, x2, y1, color);
    draw_hline(osd, stride, h, x1, x2, y1 + 1, color);
    draw_hline(osd, stride, h, x1, x2, y2, color);
    draw_hline(osd, stride, h, x1, x2, y2 - 1, color);
    draw_vline(osd, stride, h, x1, y1, y2, color);
    draw_vline(osd, stride, h, x1 + 1, y1, y2, color);
    draw_vline(osd, stride, h, x2, y1, y2, color);
    draw_vline(osd, stride, h, x2 - 1, y1, y2, color);
}

static int overlay_init(OverlayDevice *self, int w, int h,
                        int hor_stride, int ver_stride)
{
    MppOsd *o = (MppOsd *)self->priv;
    (void)hor_stride;
    (void)ver_stride;

    memset(o, 0, sizeof(*o));
    o->fd = -1;
    o->width = w;
    o->height = h;
    o->mb_w = (w + 15) / 16;
    o->mb_h = (h + 15) / 16;
    o->osd_stride = o->mb_w * 16;
    o->size = (size_t)o->mb_w * o->mb_h * 256;

    if (mpp_buffer_group_get_internal(&o->group, MPP_BUFFER_TYPE_DRM) != MPP_OK) {
        fprintf(stderr, "overlay: buffer group failed\n");
        return -1;
    }
    if (mpp_buffer_get(o->group, &o->buffer, o->size) != MPP_OK ||
        !o->buffer) {
        fprintf(stderr, "overlay: OSD buffer alloc failed (%zu)\n", o->size);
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

    dma_sync(o->fd, DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE);
    memset(o->ptr, 0, o->size);
    dma_sync(o->fd, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);

    /* palette: 0 = transparent, 1 = green */
    memset(&o->plt, 0, sizeof(o->plt));
    o->plt.data[0].val = 0;
    o->plt.data[1].val = MPP_ENC_OSD_PLT_GREEN;

    memset(&o->plt_cfg, 0, sizeof(o->plt_cfg));
    o->plt_cfg.change = MPP_ENC_OSD_PLT_CFG_CHANGE_ALL;
    o->plt_cfg.type = MPP_ENC_OSD_PLT_TYPE_USERDEF;
    o->plt_cfg.plt = &o->plt;

    memset(&o->osd_data, 0, sizeof(o->osd_data));
    o->osd_data.buf = o->buffer;
    o->osd_data.num_region = 1;
    o->osd_data.region[0].enable = 1;
    o->osd_data.region[0].inverse = 0;
    o->osd_data.region[0].start_mb_x = 0;
    o->osd_data.region[0].start_mb_y = 0;
    o->osd_data.region[0].num_mb_x = o->mb_w;
    o->osd_data.region[0].num_mb_y = o->mb_h;
    o->osd_data.region[0].buf_offset = 0;

    o->last_count = 0;

    printf("overlay: MPP OSD %dx%d, %dx%d MB, osd_size=%zu, fd=%d, ptr=%p\n",
           w, h, o->mb_w, o->mb_h, o->size, o->fd, o->ptr);
    return 0;
}

static void *overlay_get_ptr(OverlayDevice *self)
{
    MppOsd *o = (MppOsd *)self->priv;
    return o ? o->ptr : NULL;
}

static void *overlay_get_osd_data(OverlayDevice *self)
{
    MppOsd *o = (MppOsd *)self->priv;
    return o ? &o->osd_data : NULL;
}

static void *overlay_get_plt_cfg(OverlayDevice *self)
{
    MppOsd *o = (MppOsd *)self->priv;
    return o ? &o->plt_cfg : NULL;
}

static int overlay_draw_impl(OverlayDevice *self, const InferResult *result)
{
    MppOsd *o = (MppOsd *)self->priv;
    int n = 0;

    if (!o || !o->ptr)
        return -1;

    dma_sync(o->fd, DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE);

    /* 先擦掉上一帧的框 */
    for (int i = 0; i < o->last_count; ++i)
        draw_box(o->ptr, o->osd_stride, o->width, o->height,
                 &o->last_boxes[i], 0);

    if (result && result->count > 0) {
        n = result->count;
        if (n > INFER_MAX_DETECTIONS)
            n = INFER_MAX_DETECTIONS;

        for (int i = 0; i < n; ++i) {
            o->last_boxes[i] = result->boxes[i];
            draw_box(o->ptr, o->osd_stride, o->width, o->height,
                     &o->last_boxes[i], 1);
        }
    }
    o->last_count = n;

    dma_sync(o->fd, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    return 0;
}

static void overlay_destroy(OverlayDevice *self)
{
    MppOsd *o = (MppOsd *)self->priv;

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
    overlay_get_ptr,
    overlay_get_osd_data,
    overlay_get_plt_cfg,
    overlay_draw_impl,
    overlay_destroy,
};

OverlayDevice mpp_overlay_dev = {
    "mpp_osd",
    &g_overlay_ops,
    &g_osd,
    NULL,
};
