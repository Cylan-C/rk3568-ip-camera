#ifndef _IMAGE_PROC_MANAGER_H
#define _IMAGE_PROC_MANAGER_H

#include "frame.h"

typedef struct
{
    float scale;   /* 原图 -> 模型输入缩放比例 */
    int pad_x;     /* 左侧补边 */
    int pad_y;     /* 顶部补边 */
    int new_w;     /* 缩放后的宽 */
    int new_h;     /* 缩放后的高 */
} ImageTransform;

typedef struct ImageProcDevice ImageProcDevice;

typedef struct ImageProcOps
{
    int (*init)(ImageProcDevice *self);
    int (*letterbox)(ImageProcDevice *self, const VideoFrame *src,
                     int dst_fd, void *dst_addr,
                     int dst_w, int dst_h, int dst_stride,
                     ImageTransform *transform);
    int (*copy_nv12)(ImageProcDevice *self, const VideoFrame *src,
                     int dst_fd, void *dst_addr,
                     int dst_w, int dst_h, int dst_stride);
    void (*destroy)(ImageProcDevice *self);
} ImageProcOps;

struct ImageProcDevice
{
    const char *name;
    const ImageProcOps *ops;
    void *priv;
    struct ImageProcDevice *next;
};

int image_proc_system_init(void);
void image_proc_system_deinit(void);

int image_proc_letterbox(const VideoFrame *src,
                         int dst_fd, void *dst_addr,
                         int dst_w, int dst_h, int dst_stride,
                         ImageTransform *transform);

int image_proc_copy_nv12(const VideoFrame *src,
                         int dst_fd, void *dst_addr,
                         int dst_w, int dst_h, int dst_stride);

void image_proc_register(ImageProcDevice *dev);
ImageProcDevice *image_proc_select(const char *name);

#endif // _IMAGE_PROC_MANAGER_H
