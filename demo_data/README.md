# Demo data

本目录只保留 6 张说明用样本，用于展示数据格式；完整 120 张测试集、705 个标签不在仓库内。

```text
demo_data/
├─ images/      原始帧
├─ overlay/     原始帧 + 绿色检测框
├─ labels/      人工 YOLO 标签
├─ preds/       板端预测框
├─ meta.csv     6 帧对应元数据
└─ classes.txt  person
```

## 样本列表

```text
frame_000003.jpg
frame_000009.jpg
frame_000015.jpg
frame_000036.jpg
frame_000063.jpg
frame_000150.jpg
```

这些样本来自密集测试场景，均为有人图片。

## 格式

- `labels/*.txt`：`0 cx cy w h`，归一化；
- `preds/*.txt`：`x1 y1 x2 y2 score`，源图像素坐标；
- `overlay/*.jpg`：只用于标注参考，标注底图应使用 `images/`；
- `meta.csv`：`frame_id,pts_us,image,pred_count,infer_ms`。

完整评估结果在 [docs/accuracy/run_120](../docs/accuracy/run_120/)。
