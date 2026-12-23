#ifndef _OVERLAY_MANAGER_H
#define _OVERLAY_MANAGER_H

#include "infer_manager.h"

typedef struct OverlayDevice OverlayDevice;

typedef struct OverlayOps
{
    int (*init)(OverlayDevice *self, int w, int h,
                int hor_stride, int ver_stride);
    void *(*ptr)(OverlayDevice *self);
    void *(*osd_data)(OverlayDevice *self);
    void *(*plt_cfg)(OverlayDevice *self);
    int (*draw)(OverlayDevice *self, const InferResult *result);
    void (*destroy)(OverlayDevice *self);
} OverlayOps;

struct OverlayDevice
{
    const char *name;
    const OverlayOps *ops;
    void *priv;
    struct OverlayDevice *next;
};

int overlay_system_init(int w, int h, int hor_stride, int ver_stride);
void *overlay_ptr(void);
void *overlay_osd_data(void);
void *overlay_plt_cfg(void);
int overlay_draw(const InferResult *result);
void overlay_system_deinit(void);

void overlay_register(OverlayDevice *dev);
OverlayDevice *overlay_select(const char *name);

#endif // _OVERLAY_MANAGER_H
