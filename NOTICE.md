# NOTICE

## 本项目原创代码

MIT License，见 `LICENSE`。

## live555

`live555/` 目录为 live555 源码，用于构建 RTSP/RTP 服务端。

- 版权归 Live Networks, Inc.
- 许可证：LGPL 2.1
- 详见 `live555/COPYING` 与 `live555/COPYING.LESSER`

如果修改 live555 源码并分发，需要遵守 LGPL 的相应义务。

## Rockchip MPP / RGA / RKNN

`mpp_include/`、`mpp_lib/`、`third_party/rga/`、`third_party/rknn/` 中包含 Rockchip MPP、RGA、RKNN 相关头文件或运行库，版权归 Rockchip 及其相应权利人。

这些文件仅用于配合本项目在 RK3568 板卡上运行和验证。请遵守 Rockchip SDK、RKNN Toolkit2 和相应组件的许可协议；如果不具备再分发条件，请在发布仓库前移除对应二进制库，并按照 README 从本地 SDK / RKNN Toolkit2 获取。

## YOLOv8 / RKNN 模型

`models/yolov8n.onnx` 为转换前的 YOLOv8n ONNX 模型，`models/yolov8n_rga.rknn` 为量化后的 RKNN 模型。

YOLOv8 模型/权重来自 Ultralytics，相关版权和许可归 Ultralytics；使用时请遵守其许可协议。本项目只将其用于技术验证和演示。

## 演示数据

`demo_data/` 只包含少量测试帧、对应的人工 YOLO 标签、预测框和叠加参考图，用于说明数据格式和展示检测效果。它不是完整测试集，也不声明适合用于再分发或个人数据用途。

## 摄像头驱动 / ISP

OV8858 摄像头驱动、MIPI CSI、rkisp、rkcif 等属于 Rockchip BSP，未在本仓库中重新分发。
