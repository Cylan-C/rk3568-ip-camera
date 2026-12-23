# 准确率与评估方法

本项目做两类评估：

```text
1. 模型量化精度：ONNX FP32 vs RKNN w8a8
2. 部署后业务准确率：板端真实检测框 vs 人工 person 标签
```

两类评估不能混在一起。

## 1. 业务准确率

### 测试集

```text
120 张 1280×720 测试帧
全部为有人场景
GT person 框：705
预测框：673
平均每帧 GT：5.88 人
```

测试帧来自 `accuracy_dump` 的 `--frames 120 --stride 3` 采集，检出一帧保存一帧；因此 120 张全部有人，没有无人负样本。

### 匹配规则

```text
类别：person（class 0）
匹配：一对一贪心匹配
IoU 阈值：0.5
模型阈值：conf=0.35，NMS=0.45
```

### 结果

```text
TP = 535
FP = 138
FN = 170

Precision = 79.49%
Recall    = 75.89%
F1        = 77.65%
FP/帧     = 1.15
```

由于全部为有人场景且待测帧存在选帧，`FP/分钟` 不适合作为严格指标，当前只报告 `FP/帧`。

### 主要漏检

```text
frame_000036：GT 8，TP 3，FP 2，FN 5
frame_000003：GT 8，TP 4，FP 3，FN 4
frame_000009：GT 8，TP 4，FP 1，FN 4
frame_000015：GT 6，TP 2，FP 6，FN 4
frame_000069：GT 7，TP 3，FP 4，FN 4
```

漏检集中在密集、遮挡和小目标场景。当前 640×640 输入和 COCO 预训练 person 检测器是主要限制。

### 结果文件

- [accuracy_report.xlsx](accuracy/run_120/accuracy_report.xlsx)
- [per_image.csv](accuracy/run_120/per_image.csv)
- [summary.json](accuracy/run_120/summary.json)

## 2. 模型量化一致性

使用 `tools/accuracy/model_accuracy/eval_onnx_vs_rknn.py`，在同一批 120 张图片上比较 ONNX FP32 与 RKNN Toolkit2 量化的模型。

```text
ONNX：
  TP / FP / FN = 536 / 146 / 169
  Precision = 78.59%
  Recall    = 76.03%
  F1        = 77.29%

RKNN：
  TP / FP / FN = 535 / 139 / 170
  Precision = 79.38%
  Recall    = 75.89%
  F1        = 77.59%

检测结果一致性 F1：97.10%
平均匹配 IoU：96.02%
原始输出平均 cosine：93.75%
```

结论：

```text
当前 RKNN 量化没有明显精度损失。
业务指标的主要短板来自检测模型/输入分辨率/场景，而不是量化本身。
```

结果文件：

- [model_accuracy_120 摘要](accuracy/model_accuracy_120/summary.json)
- [model_accuracy_120 每图结果](accuracy/model_accuracy_120/per_image.csv)

## 3. 评估流程

```text
accuracy_dump（板端）
  → images/、overlay/、preds/、meta.csv
  → LabelImg 标注 images/，输出 labels/
  → accuracy_eval/evaluate_to_excel.py
  → accuracy_report.xlsx + per_image.csv + summary.json
```

说明：

- `labels/` 是 YOLO 格式：`0 cx cy w h`，归一化；
- `preds/` 是模型输出：`x1 y1 x2 y2 score`，源图像素坐标；
- 两者格式不同，评估脚本会分别读取并按图像尺寸匹配；
- 没有 person 的图片需要空标签；
- `overlay/` 只是画框参考图，标注底图仍应使用原图 `images/`。

## 4. 局限

```text
- 120 张全部为有人场景，缺少无人负样本
- 样本来自同一测试场景，不能代表全部应用现场
- 模型输入 640×640，小目标/遮挡损失明显
- 未对模型进行针对本项目场景的微调
- 当前为原型指标，不是产品验收指标
```

如果要提升到产品级，优先级通常是：

```text
1. 增加 300~500 张以上独立测试集，覆盖空场景、远近、遮挡、光照、多人
2. 评估事件级“有人/无人”误报率，而不只看 box-level F1
3. 评估输入分辨率、NMS、置信度阈值的影响
4. 如果仍不够，再考虑场景数据微调或替换模型
```

## 5. 说明用样本

仓库只保留 6 张说明用样本，不含完整 120 张测试集：

```text
demo_data/
├─ images/
├─ overlay/
├─ labels/
├─ preds/
└─ meta.csv
```

这些样本只用于说明数据格式和展示效果，不足以复现完整准确率。
