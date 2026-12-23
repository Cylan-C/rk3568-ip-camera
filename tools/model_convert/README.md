# YOLOv8 ONNX → RKNN

本目录只包含模型转换相关文件，不包含运行时代码。

## 文件

```text
convert_yolov8_rga.py        ONNX → RKNN 转换脚本
download_calib.py            下载校准图片的辅助脚本
calib_sample/                少量校准图片示例
```

模型文件在仓库根：

```text
models/yolov8n.onnx           转换前（NCHW）
models/yolov8n_rga.rknn       转换后（RKNN w8a8）
```

完整校准集约 351 张、92MB，不放入 Git。仓库只放 `calib_sample/` 用于验证转换流程；正式量化请使用完整校准集。

## 运行环境

- RKNN Toolkit2 2.3.2
- ONNX / onnxruntime
- Python 3.8+（推荐使用 RKNN Toolkit2 自带 env）

## 转换

```bash
cd tools/model_convert

python3 convert_yolov8_rga.py \
  --onnx ../../models/yolov8n.onnx \
  --out ../../models/yolov8n_rga.rknn \
  --calib-dir calib_sample
```

## 参数

当前模型采用与运行时检测器一致的配置：

```text
target = rk3568
do_quantization = True
quantized_algorithm = normal
quantized_method = channel
optimization_level = 3
mean_values = 0
std_values = 255
image format: RGB
```

模型仍按 **NCHW** 转换，运行时由 RGA 写 NHWC/UINT8 输入，并设置 RKNN input 属性为 NHWC。不要直接对 ONNX 插 Transpose，也不要改成 NHWC ONNX。

## 注意

- `yolov8n.onnx` 来自 Ultralytics，模型/权重有独立许可；
- 校准集图片仅用于量化，不需要标注；
- 使用 `calib_sample/` 只能验证脚本流程，不能保证量化精度；
- 模型转换与运行时代码分离，运行时只需要 `models/yolov8n_rga.rknn`。
