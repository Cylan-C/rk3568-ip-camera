# RK3568 IP Camera + YOLOv8/RKNN

基于 **RK3568 / LubanCat-2N-V3** 的边缘智能摄像头原型：  
**V4L2 采集 → MPP 硬件 H.264 编码 → live555 RTSP 推流**，同时在边缘侧接入 **RGA + RKNN YOLOv8n person 检测**，并对两种 AI 叠加方案 A/B 做工程对比。

> 目标定位：园区/楼宇场景的**人员出现检测原型**。  
> 本文重点不是“追求最高检测准确率”，而是验证：**加入 AI 后，视频链路仍然完整、流畅**。

---

## 演示

### 截图

<p align="center">
  <img src="assets/screenshots/demo_ai_off_latency.jpg" width="42%">
  <img src="assets/screenshots/demo_ai_on_overlay.jpg" width="42%">
</p>

<p align="center">
  <i>左：AI 关闭，端到端延时对比；右：AI 开启，RTSP 视频与 MPP OSD 检测框。</i>
</p>

检测框画在源帧上的示例：

![overlay example](assets/screenshots/overlay_example.jpg)

### GIF 演示

<p align="center">
  <img src="assets/screenshots/demo_ai_off.gif" width="240" alt="AI off demo">
  <img src="assets/screenshots/demo_ai_on.gif" width="240" alt="AI on demo">
</p>

<p align="center">
  <i>左：AI 关闭；右：AI 开启，检测框叠加在 RTSP 视频上。</i>
</p>

GIF 是从 45 秒手机录屏中截取的预览。完整 MP4 保留在本地 `release_assets/videos/`，没有提交进 Git；GitHub Release 页面也保留了 GIF 演示：

- [GitHub Release v2.0-yolo](https://github.com/Cylan-C/rk3568-ip-camera/releases/tag/v2.0-yolo)

---

## 特性

- **V4L2 mplane 采集**：NV12，1280×720@30
- **dmabuf 零拷贝**：`VIDIOC_EXPBUF` → `mpp_buffer_import`
- **MPP 硬件编码**：H.264，CBR，GOP 可配置
- **live555 RTSP**：H264 + SPS/PPS，支持 TCP 拉流和 NAL 队列
- **RGA 预处理**：V4L2 dmabuf → RGA letterbox → RKNN input
- **RKNN YOLOv8n**：person 检测，约 10fps
- **AI 叠加方案 A/B**：
  - A：RGA 拷贝到 `enc_buf` + CPU 画框
  - B：V4L2 直连 MPP（编码零拷贝）+ MPP 内部 OSD
- **C 语言 manager + 虚表分层架构**：V4L2 / encoder / stream / infer / overlay 解耦
- **运行指标**：帧率、码率、队列、丢帧、检测、CPU、温度、内存
- **模型转换与准确率工具**：YOLOv8 ONNX → RKNN 量化、板端预测采集、手工标注评估

---

## 架构

### 基础视频链路

```text
OV8858 (MIPI CSI)
  → rkisp → /dev/video0（NV12，V4L2 mplane）
  → VIDIOC_EXPBUF（dmabuf）
  → mpp_buffer_import
  → MPP H.264
  → Annex-B NAL 拆分
  → NalQueue（有界，必要时丢旧帧）
  → live555 H264VideoRTPSink
  → RTSP → 客户端
```

### AI 检测路径

```text
V4L2 dmabuf
  → RGA letterbox（零拷贝读取源帧，写入 RKNN input dmabuf）
  → RKNN YOLOv8n（person）
  → DFL 解码 + NMS
  → 最新检测结果
  → overlay → 编码输出
```

### 线程与队列

```text
采集/编码路径：
  采集线程 → MPP 编码 → NAL 队列 → live555 事件循环

检测路径：
  检测线程 → 最新帧 → RGA → RKNN → 最新结果

A/B 差异只在编码/叠加路径，检测路径相同。
```

---

## A / B 方案对比

| 项目 | A：CPU overlay | B：MPP OSD |
|---|---|---|
| 目录 | `schemes/scheme_a_cpu_overlay` | `schemes/scheme_b_mpp_osd` |
| 编码路径 | V4L2 → RGA 拷贝到 `enc_buf` → MPP | V4L2 → MPP 直接编码 |
| 编码路径拷贝 | 每帧多一次 RGA 拷贝 | 零拷贝 |
| 叠加方式 | CPU 画框 | MPP 内部 OSD |
| 检测路径 | 相同 | 相同 |
| 优点 | overlay 灵活，适合复杂图形/文字 | 编码路径干净，结构省 |
| 代价 | 多一次拷贝，占用 CPU/RGA | OSD 能力受 MPP 限制 |

### 关键结论

```text
A/B 没有稳定赢家。
B 的编码路径是零拷贝，A 的 overlay 更灵活；
两轮测试中 A/B 延时差异方向出现过反转，差异在几十毫秒量级。
```

详细数据见 [docs/ab_comparison.md](docs/ab_comparison.md)。

---

## 实测结果

测试平台：RK3568 / Linux 4.19.232 / 1280×720@30 / VLC TCP，约 40 分钟。

### 视频与 AI 运行指标（第二轮 `data_2`）

| 指标 | AI off | A（CPU overlay） | B（MPP OSD） |
|---|---:|---:|---:|
| 采集/编码帧率 | 29.88 fps | 29.88 fps | 29.88 fps |
| 检测帧率 | — | 9.99 fps | 9.99 fps |
| 推理平均耗时 | — | 38.2 ms | 37.8 ms |
| MPP 输入拷贝 | 0 | 2.36 ms | 0 |
| overlay 滞后 | — | 116.0 ms | 117.2 ms |
| CPU 平均 | 16.37% | 29.69% | 28.78% |
| 温度平均 / 最高 | 51.2 / 54.4°C | 55.3 / 57.2°C | 55.8 / 57.2°C |
| RSS | 16.9 MB | 42.8 MB | 42.6 MB |
| `drop_full` | 0 | 0 | 0 |
| `v4l2_timeout` | 0 | 0 | 0 |

结论：

- AI 开启后，视频采集/编码/推流仍然保持；
- 检测路径异步执行，不阻塞编码路径；
- overlay 滞后约 116 ms 属于“检测结果相对源帧”的滞后，不是端到端延时。

### 端到端延时

| 轮次 | AI off | A | B |
|---|---:|---:|---:|
| 第 1 轮均值 / P95 | 384.72 / 444.55 ms | 395.32 / 454.00 ms | 369.38 / 445.00 ms |
| 第 2 轮均值 / P95 | 448.22 / 510.00 ms | 407.96 / 509.55 ms | 428.90 / 506.20 ms |

第 1 轮 B 更低，第 2 轮 A 更低，说明 A/B 延时差异并不稳定。测试条件未完全受控，不能据此宣布某一方案绝对更快。

原始数据和分析：

- [延时分析 1](docs/performance/delay_analysis_1.xlsx)
- [延时分析 2](docs/performance/delay_analysis_2.xlsx)
- [性能与延时说明](docs/performance.md)

---

## 准确率

### 业务准确率

当前仓库包含 120 张密集场景测试帧的评估结果：

```text
GT person 框：705
预测框：673
TP / FP / FN：535 / 138 / 170

Precision = 79.49%
Recall    = 75.89%
F1        = 77.65%
FP/帧     = 1.15
```

这 120 张全部为有人场景，**没有无人场景**，所以这组数据只能评估多人检出能力，不能评估空场景误报。

### 模型量化一致性

同一批 120 张图片上，ONNX FP32 与 RKNN w8a8 的结果：

```text
ONNX F1：77.29%
RKNN F1：77.59%
检测一致性 F1：97.10%
平均匹配 IoU：96.02%
```

结论：当前 RKNN 量化没有造成明显的额外精度损失；主要短板是密集、遮挡、小目标场景下的模型能力。

详细说明：[docs/accuracy.md](docs/accuracy.md)

---

## 仓库结构

```text
rk3568_yolo_camera/
├─ schemes/
│  ├─ scheme_a_cpu_overlay/      # A：RGA copy + CPU overlay
│  └─ scheme_b_mpp_osd/          # B：V4L2 → MPP + MPP OSD
├─ models/
│  ├─ yolov8n.onnx               # 转换前
│  └─ yolov8n_rga.rknn           # 转换后
├─ tools/
│  ├─ model_convert/             # ONNX → RKNN 转换
│  └─ accuracy/                  # 板端采集、业务评估、模型评估
├─ docs/
│  ├─ ab_comparison.md           # A/B 架构与性能对比
│  ├─ performance.md             # 性能数据说明
│  ├─ accuracy.md                # 准确率结果与局限
│  ├─ bringup_notes.md           # 调试记录
│  └─ performance/               # 原始指标、延时分析
├─ demo_data/                    # 少量说明用样本（6 帧）
├─ assets/screenshots/           # README 截图
└─ release_assets/               # 视频，供 Release 使用，不进 Git
```

---

## 快速开始

### 1. 工具链

需要 RK3568 交叉工具链：

```text
aarch64-rockchip-linux-gnu-
```

确保 `CROSS_COMPILE` / `PATH` 指向你的工具链，并让编译器能找到工具链自带的 `libisl` 等库。

### 2. 编译 live555

两个 scheme 各自保留了一份 live555 源码。以 B 为例：

```bash
cd schemes/scheme_b_mpp_osd/live555
./genMakefiles linux
make -j4
cd ..
```

### 3. 编译方案

```bash
cd schemes/scheme_b_mpp_osd
make -j4
```

A 同理：

```bash
cd schemes/scheme_a_cpu_overlay
make -j4
```

### 4. 运行

```bash
cd schemes/scheme_b_mpp_osd

export RK_CAM_CONFIG=$PWD/config/rk_cam_rtsp.conf
export RK_METRICS_FILE=$PWD/data/metrics.csv
mkdir -p data

./rk_cam_rtsp
```

拉流：

```bash
ffplay -rtsp_transport tcp -fflags nobuffer -flags low_delay -framedrop \
       rtsp://<board-ip>:8554/live
```

方案 A 与方案 B 的启动方式相同，只是运行的目录和配置不同。

---

## 模型转换

转换脚本位于 [tools/model_convert/](tools/model_convert/)，和运行时代码分开。

```bash
cd tools/model_convert

python3 convert_yolov8_rga.py \
  --onnx ../../models/yolov8n.onnx \
  --out ../../models/yolov8n_rga.rknn \
  --calib-dir calib_sample
```

完整校准集 351 张约 92MB，不适合放进 Git；仓库只放 `calib_sample/`，只用于验证转换流程。正式量化时请使用完整校准集。

### 准确率工具

```text
tools/accuracy/
├─ accuracy_dump/       # 板端：采集源帧、overlay 参考图、预测框
├─ accuracy_eval/       # 读取 labels/preds，输出 Excel + 图表
├─ model_accuracy/      # ONNX vs RKNN 模型级评估
└─ business_accuracy/   # 早期业务评估脚本
```

板端采集：

```bash
cd tools/accuracy/accuracy_dump
make

./accuracy_dump \
  --model ../../../models/yolov8n_rga.rknn \
  --out ./accuracy_data \
  --frames 120 \
  --stride 3
```

输出包含：

```text
accuracy_data/images/     原始帧
accuracy_data/overlay/    画框参考图
accuracy_data/preds/      检测框
accuracy_data/meta.csv
```

然后用 LabelImg 在 `images/` 上标 person，把 YOLO 标签放到 `labels/`，再运行：

```bash
cd tools/accuracy

python3 accuracy_eval/evaluate_to_excel.py \
  --images accuracy_dump/accuracy_data/images \
  --labels accuracy_dump/accuracy_data/labels \
  --preds accuracy_dump/accuracy_data/preds \
  --out accuracy_dump/accuracy_eval_results
```

---

## 版本历史

| 版本 | 内容 |
|---|---|
| `v1.0-no-ai` | V4L2 → MPP → live555 基础视频链路；manager/虚表架构；内存泄漏修复；live555 NalQueue 调整 |
| `v2.0-yolo` | 加入 RGA/RKNN YOLOv8 检测；A/B 两种 overlay 方案；模型转换；准确率评估工具 |

v1 仍可通过 tag 查看：

```text
https://github.com/Cylan-C/rk3568-ip-camera/tree/v1.0-no-ai
```

### v1 到 v2 的关键工作

- 用 C 函数指针实现 `VideoDevice` / `EncoderDevice` / `StreamDevice` manager 分层；
- 定位并修复 `mpp_frame_init()` 未配对 `mpp_frame_deinit()` 导致的内存泄漏：
  55 分钟 RSS 增长从约 +33.42MB 降到 +0.46MB；
- 调整 live555 的 NAL 队列和有界丢旧帧策略，处理码流发送侧缓冲；
- 记录 V4L2/MIPI 日志刷屏、MaskROM 恢复 boot 分区、OV8858 设备树等调试过程；
- 解决 RGA 1.9 与板端 glibc 2.28 的 ABI 不匹配，改用 RGA 1.10.1；
- v2 把检测路径异步接入，保持视频采集/编码/RTSP 链路的完整性。

---

## 已知限制

- 当前模型输入 640×640，检测 person 单类；密集/遮挡/小目标场景 Recall 偏低；
- 准确率测试样本是离散/选定帧，不是完整连续视频；空场景样本不足；
- 单客户端 RTSP；未做多客户端；
- 未接入音频、录像、人脸识别或云端服务；
- 本项目定位为原型，不把当前准确率当作产品级指标。

---

## 文档

- [A/B 对比](docs/ab_comparison.md)
- [性能与延时数据](docs/performance.md)
- [准确率与方法](docs/accuracy.md)
- [调试记录](docs/bringup_notes.md)
- [模型转换](tools/model_convert/README.md)
- [准确率工具](tools/accuracy/README.md)

---

## License

本项目原创代码使用 MIT License，见 [LICENSE](LICENSE)。  
live555 使用 LGPL 2.1；Rockchip MPP/RGA/RKNN 及 YOLOv8 模型有各自许可，详见 [NOTICE.md](NOTICE.md)。
