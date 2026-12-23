# accuracy_eval

读取：

```text
images/   原始帧
labels/   YOLO 标注 0 cx cy w h
preds/    每帧同名 txt：x1 y1 x2 y2 score
```

计算 person 检测：

```text
TP / FP / FN
Precision / Recall / F1
FP/帧
FP/分钟（仅连续视频帧时有效）
```

输出：

```text
per_image.csv
summary.json
accuracy_report.xlsx
```

Excel 内含：

```text
Summary sheet：
  指标汇总 + TP/FP/FN 柱状图
PerImage sheet：
  每帧统计 + 每帧 TP/FP/FN 折线图
```

## 运行

建议在 Windows/宿主 Python 运行（需要 `openpyxl` 和 `Pillow`）：

```bash
python evaluate_to_excel.py \
  --images ../accuracy_dump/accuracy_data/images \
  --labels ../accuracy_dump/accuracy_data/labels \
  --preds ../accuracy_dump/accuracy_data/preds \
  --out ../accuracy_dump/accuracy_eval_results
```

如果要在 VM 跑，需要先给对应 Python 安装：

```bash
pip install openpyxl Pillow
```

## 标注

用 LabelImg 标 `person`，保存 YOLO 格式：

```text
0 cx cy w h
```

没有人的图片，标签为空文件。

## 注意

```text
- 所有图片都被处理，不是只处理有框的图片
- 预测文件为空也会计算 FN
- 标注文件为空会计算 FP
- FP/分钟 仅在连续视频帧时有效；离散抽帧不要把它当严格结果
- --fps 默认 0，此时不计算 FP/分钟；只有连续视频帧才显式传入 --fps
```
