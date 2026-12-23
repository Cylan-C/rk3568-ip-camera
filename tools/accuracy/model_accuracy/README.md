# model_accuracy

## 环境

```text
RKNN Toolkit2: 2.3.2
ONNX Runtime: 1.19.2
Python: 3.8
```

可在 RKNN Toolkit2 的 conda 环境里运行。

## 用法

```bash
cd tools/accuracy/model_accuracy

python eval_onnx_vs_rknn.py \
  --onnx ../../../models/yolov8n.onnx \
  --calib-dir ../../model_convert/calib_sample \
  --test-dir ../accuracy_dump/accuracy_data/images \
  --labels-dir ../accuracy_dump/accuracy_data/labels \
  --out ../accuracy_dump/model_accuracy_results
```

仓库只包含 `calib_sample/`，完整 351 张校准集不进入 Git。正式模型转换/量化时请用完整校准集。

## 输出

```text
summary.json       模型级对比汇总
per_image.csv      每张图片的 ONNX/RKNN 结果
preds_onnx/        每张图片的 ONNX 预测
preds_rknn/        每张图片的 RKNN 预测
```

当前 120 张图片的结果摘要见 [docs/accuracy.md](../../../docs/accuracy.md)。
