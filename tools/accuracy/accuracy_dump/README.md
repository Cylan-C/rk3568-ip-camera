# accuracy_dump

板端准确率采集工具：

```text
V4L2 采集 → RGA letterbox → RKNN 检测
```

每 `stride` 帧处理一次，保存：

```text
accuracy_data/
├─ images/frame_xxxx.jpg       原始 1280×720 源帧
├─ overlay/frame_xxxx.jpg      原始帧 + 绿色检测框，标注参考
├─ preds/frame_xxxx.txt        x1 y1 x2 y2 score，源图像素坐标
└─ meta.csv                    frame_id / pts_us / 图片 / 预测数量 / infer_ms
```

## 编译

`accuracy_dump` 复用 `scheme_b_mpp_osd` 的 V4L2 / RGA / RKNN 目标文件，所以先编译 B：

```bash
cd schemes/scheme_b_mpp_osd
make -j4
```

然后：

```bash
cd tools/accuracy/accuracy_dump
make
```

Makefile 中已包含 rpath，运行时会从 `schemes/scheme_b_mpp_osd` 加载 `librknnrt.so` 和 `librga.so`。

## 板端运行

```bash
cd tools/accuracy/accuracy_dump

./accuracy_dump \
  --model ../../../models/yolov8n_rga.rknn \
  --out ./accuracy_data \
  --frames 120 \
  --stride 3
```

`stride=3` 表示每 3 个采集帧检测一次；在 30fps 采集下约对应 10fps 检测。

## 参数

```text
--frames  保存多少张测试帧，默认 60
--stride  每隔多少采集帧处理一次，默认 3
--out     输出目录，默认 ./accuracy_data
--model   模型路径
```

## 标注

用 LabelImg 在 `images/` 上标 person，保存 YOLO 格式到 `labels/`。  
`overlay/` 只作为画框参考，不要把模型预测直接当 GT。
