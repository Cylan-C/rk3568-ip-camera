# Accuracy tools

本目录和运行时 scheme 代码分开，包含：

```text
accuracy_dump/       板端：采集源帧、overlay 参考图、预测框
accuracy_eval/       读取 labels/preds，输出 TP/FP/FN、P/R/F1、Excel 和图表
model_accuracy/      ONNX FP32 vs RKNN w8a8 的模型级对比
business_accuracy/   早期业务评估脚本
```

## 1. 板端采集

先编译 `scheme_b_mpp_osd`，因为 `accuracy_dump` 复用了它的 V4L2/RGA/RKNN 目标文件。

```bash
cd tools/accuracy/accuracy_dump
make

./accuracy_dump \
  --model ../../../models/yolov8n_rga.rknn \
  --out ./accuracy_data \
  --frames 120 \
  --stride 3
```

输出：

```text
accuracy_data/
├─ images/     原始帧
├─ overlay/    原始帧 + 绿色检测框，标注参考
├─ preds/      x1 y1 x2 y2 score，源图像素坐标
└─ meta.csv
```

## 2. 人工标注

用 LabelImg 在 `accuracy_data/images/` 上标 person，保存 YOLO 格式：

```text
0 cx cy w h
```

- 没有人的图片：保存空标签文件；
- `overlay/` 只作为参考图，不能直接把模型预测当 GT；
- 标签文件与图片同名，放在 `accuracy_data/labels/`。

## 3. 业务准确率评估

```bash
pip install openpyxl Pillow

python3 accuracy_eval/evaluate_to_excel.py \
  --images accuracy_dump/accuracy_data/images \
  --labels accuracy_dump/accuracy_data/labels \
  --preds accuracy_dump/accuracy_data/preds \
  --out accuracy_dump/accuracy_eval_results
```

输出：

```text
per_image.csv
summary.json
accuracy_report.xlsx
```

`accuracy_report.xlsx` 中的 `Summary` 包含 TP/FP/FN 和柱状图，`PerImage` 包含每张图片的统计和折线图。

## 4. 模型量化精度

在 RKNN Toolkit2 环境运行：

```bash
cd model_accuracy
python eval_onnx_vs_rknn.py \
  --onnx ../../../models/yolov8n.onnx \
  --calib-dir ../../model_convert/calib_sample \
  --test-dir ../accuracy_dump/accuracy_data/images \
  --labels-dir ../accuracy_dump/accuracy_data/labels \
  --out ../accuracy_dump/model_accuracy_results
```

完整校准集不在仓库内，需从项目本地或 Release 获取；仓库只保留 `calib_sample/` 用于验证脚本。

本仓库的 [docs/accuracy.md](../../docs/accuracy.md) 保留了当前 120 张数据的模型量化对比结论。
