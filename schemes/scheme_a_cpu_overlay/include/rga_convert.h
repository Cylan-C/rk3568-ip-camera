#ifndef _RGA_CONVERT_H
#define _RGA_CONVERT_H

#include "image_proc_manager.h"

int rga_letterbox_nv12_to_mem(const VideoFrame *src,
                              int dst_fd, void *dst_addr,
                              int dst_w, int dst_h, int dst_stride,
                              ImageTransform *transform);

int rga_copy_nv12(const VideoFrame *src,
                  int dst_fd, void *dst_addr,
                  int dst_w, int dst_h, int dst_stride);

#endif // _RGA_CONVERT_H
