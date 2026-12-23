#ifndef _INFER_MANAGER_H
#define _INFER_MANAGER_H

#include <stdint.h>

#define INFER_MAX_DETECTIONS 100

typedef struct
{
    float x1;
    float y1;
    float x2;
    float y2;
    float score;
} InferBox;

typedef struct
{
    InferBox boxes[INFER_MAX_DETECTIONS];
    int count;
    double infer_ms;

    uint64_t src_frame_id;
    int64_t  src_pts_us;
    int64_t  done_us;
} InferResult;

typedef struct InferDevice InferDevice;

/*
 * 推理设备接口。
 * 预处理由 image_proc 完成，推理层只暴露输入 dma-buf 和 run/get_result。
 */
typedef struct InferOps
{
    int (*init)(InferDevice *self, const char *model_path,
                float conf_thresh, float nms_thresh);
    int (*input_fd)(InferDevice *self);
    int (*input_width)(InferDevice *self);
    int (*input_height)(InferDevice *self);
    int (*input_stride)(InferDevice *self);
    const unsigned char *(*input_rgb)(InferDevice *self);

    int (*run)(InferDevice *self);
    int (*get_result)(InferDevice *self, InferResult *result);
    void (*destroy)(InferDevice *self);
} InferOps;

struct InferDevice
{
    const char *name;
    const InferOps *ops;
    void *priv;
    struct InferDevice *next;
};

int infer_system_init(void);
InferDevice *infer_select(const char *name);
void infer_system_deinit(void);

void infer_register(InferDevice *dev);
InferDevice *infer_dev_select(const char *name);

#endif // _INFER_MANAGER_H
