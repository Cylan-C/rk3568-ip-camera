# Accuracy results

本目录保存当前 120 张密集场景测试的评估结果和模型量化一致性结果。

## 目录

```text
run_120/                    # 业务准确率
├─ accuracy_report.xlsx
├─ per_image.csv
└─ summary.json

model_accuracy_120/         # ONNX vs RKNN 模型级对比
├─ summary.json
└─ per_image.csv
```

当前结果：

```text
业务准确率：P 79.49% / R 75.89% / F1 77.65%
模型一致性：ONNX F1 77.29% / RKNN F1 77.59%
检测一致性 F1：97.10%
```

测试集 120 张全部为有人场景，没有无人负样本；详见 [../accuracy.md](../accuracy.md)。
