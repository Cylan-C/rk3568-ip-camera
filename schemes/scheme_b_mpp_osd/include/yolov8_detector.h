#ifndef _YOLOV8_DETECTOR_H
#define _YOLOV8_DETECTOR_H

#include "infer_manager.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Yolov8Handle Yolov8Handle;

Yolov8Handle *yolov8_create(void);
int yolov8_init(Yolov8Handle *h, const char *model_path,
                float conf_thresh, float nms_thresh);
int yolov8_input_fd(Yolov8Handle *h);
int yolov8_input_width(Yolov8Handle *h);
int yolov8_input_height(Yolov8Handle *h);
int yolov8_input_stride(Yolov8Handle *h);
const unsigned char *yolov8_input_rgb(Yolov8Handle *h);
int yolov8_run(Yolov8Handle *h);
int yolov8_get_result(Yolov8Handle *h, InferResult *result);
void yolov8_destroy(Yolov8Handle *h);

extern InferDevice yolov8_infer_dev;

#ifdef __cplusplus
}
#endif

#endif // _YOLOV8_DETECTOR_H
