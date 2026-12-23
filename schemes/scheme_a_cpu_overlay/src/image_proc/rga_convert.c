#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "im2d.h"
#include "rga.h"
#include "image_proc_manager.h"
#include "rga_convert.h"

static unsigned char clamp_u8(int v)
{
    if (v < 0) return 0;
    if (v > 255) return 255;
    return (unsigned char)v;
}

static int cpu_letterbox(const VideoFrame *src, unsigned char *dst,
                         int dst_w, int dst_h, int dst_stride,
                         ImageTransform *t)
{
    const unsigned char *y_plane;
    const unsigned char *uv_plane;
    int sw, sh, new_w, new_h, pad_x, pad_y;
    float scale;

    if (!src || !src->data || !dst || src->format != VIDEO_FORMAT_NV12)
        return -1;

    sw = src->width;
    sh = src->height;
    y_plane = src->data;
    uv_plane = src->data + (size_t)src->hor_stride * src->ver_stride;

    scale = fminf((float)dst_w / sw, (float)dst_h / sh);
    new_w = (int)roundf(sw * scale);
    new_h = (int)roundf(sh * scale);
    if (new_w < 1) new_w = 1;
    if (new_h < 1) new_h = 1;
    pad_x = (dst_w - new_w) / 2;
    pad_y = (dst_h - new_h) / 2;

    if (t) {
        t->scale = scale;
        t->new_w = new_w;
        t->new_h = new_h;
        t->pad_x = pad_x;
        t->pad_y = pad_y;
    }

    for (int y = 0; y < dst_h; ++y) {
        unsigned char *row = dst + (size_t)y * dst_stride * 3;
        for (int x = 0; x < dst_w; ++x) {
            int sx = x - pad_x;
            int sy = y - pad_y;
            unsigned char *p = row + (size_t)x * 3;

            if (sx < 0 || sy < 0 || sx >= new_w || sy >= new_h) {
                p[0] = p[1] = p[2] = 114;
                continue;
            }

            int src_x = (int)(sx / scale);
            int src_y = (int)(sy / scale);
            if (src_x < 0) src_x = 0;
            if (src_y < 0) src_y = 0;
            if (src_x >= sw) src_x = sw - 1;
            if (src_y >= sh) src_y = sh - 1;

            int Y = y_plane[(size_t)src_y * src->hor_stride + src_x];
            int U = uv_plane[(size_t)(src_y / 2) * src->hor_stride
                             + (src_x / 2) * 2];
            int V = uv_plane[(size_t)(src_y / 2) * src->hor_stride
                             + (src_x / 2) * 2 + 1];

            int c = Y - 16;
            int d = U - 128;
            int e = V - 128;
            p[0] = clamp_u8((298 * c + 409 * e + 128) >> 8);
            p[1] = clamp_u8((298 * c - 100 * d - 208 * e + 128) >> 8);
            p[2] = clamp_u8((298 * c + 516 * d + 128) >> 8);
        }
    }
    return 0;
}

static int cpu_copy_nv12(const VideoFrame *src, unsigned char *dst,
                         int dst_w, int dst_h, int dst_stride)
{
    size_t y_bytes, uv_bytes;

    if (!src || !src->data || !dst || src->format != VIDEO_FORMAT_NV12)
        return -1;
    if (src->width != dst_w || src->height != dst_h)
        return -1;

    y_bytes = (size_t)src->width * src->height;
    uv_bytes = y_bytes / 2;

    for (int y = 0; y < src->height; ++y)
        memcpy(dst + (size_t)y * dst_stride,
               src->data + (size_t)y * src->hor_stride,
               (size_t)src->width);

    unsigned char *dst_uv = dst + (size_t)dst_stride * dst_h;
    const unsigned char *src_uv = src->data
                                + (size_t)src->hor_stride * src->ver_stride;
    for (int y = 0; y < src->height / 2; ++y)
        memcpy(dst_uv + (size_t)y * dst_stride,
               src_uv + (size_t)y * src->hor_stride,
               (size_t)src->width);

    (void)uv_bytes;
    return 0;
}

int rga_letterbox_nv12_to_mem(const VideoFrame *src,
                              int dst_fd, void *dst_addr,
                              int dst_w, int dst_h, int dst_stride,
                              ImageTransform *transform)
{
    rga_buffer_t rsrc;
    rga_buffer_t rdst;
    im_rect src_rect;
    im_rect dst_rect;
    IM_STATUS st;
    int use_virt;
    float scale;
    int new_w, new_h, pad_x, pad_y;

    if (!src || !transform || dst_w <= 0 || dst_h <= 0)
        return -1;
    if (dst_stride <= 0) dst_stride = dst_w;

    scale = fminf((float)dst_w / src->width, (float)dst_h / src->height);
    new_w = (int)roundf(src->width * scale);
    new_h = (int)roundf(src->height * scale);
    if (new_w < 1) new_w = 1;
    if (new_h < 1) new_h = 1;
    pad_x = (dst_w - new_w) / 2;
    pad_y = (dst_h - new_h) / 2;

    transform->scale = scale;
    transform->new_w = new_w;
    transform->new_h = new_h;
    transform->pad_x = pad_x;
    transform->pad_y = pad_y;

    use_virt = (getenv("RGA_VIRT") != NULL && src->data && dst_addr);
    if (use_virt) {
        rsrc = wrapbuffer_virtualaddr(src->data, src->width, src->height,
                                      RK_FORMAT_YCbCr_420_SP);
        rdst = wrapbuffer_virtualaddr(dst_addr, dst_w, dst_h,
                                      RK_FORMAT_RGB_888);
    } else {
        rsrc = wrapbuffer_fd_t(src->fd, src->width, src->height,
                               src->hor_stride, src->ver_stride,
                               RK_FORMAT_YCbCr_420_SP);
        rdst = wrapbuffer_fd_t(dst_fd, dst_w, dst_h, dst_stride, dst_h,
                               RK_FORMAT_RGB_888);
    }

    memset(&src_rect, 0, sizeof(src_rect));
    memset(&dst_rect, 0, sizeof(dst_rect));
    src_rect.width = src->width;
    src_rect.height = src->height;
    dst_rect.x = pad_x;
    dst_rect.y = pad_y;
    dst_rect.width = new_w;
    dst_rect.height = new_h;

    st = improcess(rsrc, rdst, (rga_buffer_t){0},
                   src_rect, dst_rect, (im_rect){0}, IM_SYNC);
    if (st == IM_STATUS_SUCCESS)
        return 0;

    fprintf(stderr, "RGA letterbox failed: %d, fallback CPU\n", (int)st);
    return cpu_letterbox(src, (unsigned char *)dst_addr,
                         dst_w, dst_h, dst_stride, transform);
}

int rga_copy_nv12(const VideoFrame *src,
                  int dst_fd, void *dst_addr,
                  int dst_w, int dst_h, int dst_stride)
{
    rga_buffer_t rsrc;
    rga_buffer_t rdst;
    im_rect src_rect;
    im_rect dst_rect;
    IM_STATUS st;
    int use_virt;

    if (!src || dst_w <= 0 || dst_h <= 0)
        return -1;
    if (dst_stride <= 0) dst_stride = dst_w;
    if (src->width != dst_w || src->height != dst_h)
        return -1;

    use_virt = (getenv("RGA_VIRT") != NULL && src->data && dst_addr);
    if (use_virt) {
        rsrc = wrapbuffer_virtualaddr(src->data, src->width, src->height,
                                      RK_FORMAT_YCbCr_420_SP);
        rdst = wrapbuffer_virtualaddr(dst_addr, dst_w, dst_h,
                                      RK_FORMAT_YCbCr_420_SP);
    } else {
        rsrc = wrapbuffer_fd_t(src->fd, src->width, src->height,
                               src->hor_stride, src->ver_stride,
                               RK_FORMAT_YCbCr_420_SP);
        rdst = wrapbuffer_fd_t(dst_fd, dst_w, dst_h, dst_stride, dst_h,
                               RK_FORMAT_YCbCr_420_SP);
    }

    memset(&src_rect, 0, sizeof(src_rect));
    memset(&dst_rect, 0, sizeof(dst_rect));
    src_rect.width = src->width;
    src_rect.height = src->height;
    dst_rect.width = dst_w;
    dst_rect.height = dst_h;

    st = improcess(rsrc, rdst, (rga_buffer_t){0},
                   src_rect, dst_rect, (im_rect){0}, IM_SYNC);
    if (st == IM_STATUS_SUCCESS)
        return 0;

    fprintf(stderr, "RGA copy failed: %d, fallback CPU\n", (int)st);
    return cpu_copy_nv12(src, (unsigned char *)dst_addr,
                         dst_w, dst_h, dst_stride);
}

static int rga_proc_init(ImageProcDevice *self)
{
    (void)self;
    return 0;
}

static int rga_proc_letterbox(ImageProcDevice *self, const VideoFrame *src,
                              int dst_fd, void *dst_addr,
                              int dst_w, int dst_h, int dst_stride,
                              ImageTransform *transform)
{
    (void)self;
    return rga_letterbox_nv12_to_mem(src, dst_fd, dst_addr,
                                     dst_w, dst_h, dst_stride, transform);
}

static int rga_proc_copy(ImageProcDevice *self, const VideoFrame *src,
                         int dst_fd, void *dst_addr,
                         int dst_w, int dst_h, int dst_stride)
{
    (void)self;
    return rga_copy_nv12(src, dst_fd, dst_addr, dst_w, dst_h, dst_stride);
}

static void rga_proc_destroy(ImageProcDevice *self)
{
    (void)self;
}

static const ImageProcOps g_rga_ops = {
    rga_proc_init,
    rga_proc_letterbox,
    rga_proc_copy,
    rga_proc_destroy,
};

ImageProcDevice rga_image_proc_dev = {
    "rga",
    &g_rga_ops,
    NULL,
    NULL,
};
