# business_accuracy

## 需要的输入

```text
images/
  scene1_0001.png
  scene1_0002.png
  ...

labels/
  scene1_0001.txt      # YOLO: 0 cx cy w h，归一化
  ...

preds/
  scene1_0001.txt      # 每行: x1 y1 x2 y2 score，源图像素坐标
  ...
```

没有目标的帧：

```text
labels/frame.txt 可以为空
preds/frame.txt 可以为空
```

## 运行

```bash
python evaluate_detections.py \
  --images ./images \
  --labels ./labels \
  --preds ./preds \
  --out ./results
```

参数：

```text
--conf        预测分数阈值，默认 0.0（预测文件已经过滤时保持 0）
--iou         匹配 IoU 阈值，默认 0.5
--fps         连续视频帧时的帧率，用于估算 FP/分钟
```

## 输出

```text
per_image.csv
summary.json
```

汇总指标：

```text
TP / FP / FN
Precision
Recall
F1
FP/帧
FP/分钟（连续帧时有效）
```

## 采集要求

业务准确率应使用板端实际检测结果。采集时：

```text
1. 1280×720 原始源帧
2. 保存全部采样帧，不能只保存有检测框的帧
3. 记录 frame_id 和预测框
4. 预测坐标统一为源图 1280×720
5. 人工标注 person
```

如果后续在 10 项目增加 accuracy dump：

```text
每个采样帧保存：
  images/frame_0001.png
  preds/frame_0001.txt
  frame_meta.csv（frame_id、时间戳）
```

本目录负责评估，不负责修改 10 项目的采集代码。
