# A / B 方案对比

## 1. 对比范围

只在 **AI 开启**时区分 A 和 B；AI 关闭作为共同基线。

| 方案 | 目录 | 编码/叠加路径 |
|---|---|---|
| A | `schemes/scheme_a_cpu_overlay` | V4L2 → RGA 拷贝到 `enc_buf`（MPP 输入）→ CPU 画框 → MPP |
| B | `schemes/scheme_b_mpp_osd` | V4L2 → MPP 直接编码（零拷贝）+ MPP 编码器内部 OSD |
| AI off | 共同基线 | 不检测、不叠加，只保留采集/编码/RTSP |

### 两种方案的检测路径相同

```text
V4L2 dmabuf → RGA（零拷贝读取，做 letterbox）→ RKNN
→ 最新检测结果（约 10fps）→ 叠加
```

因此 A/B 的性能差异主要来自 **编码输入和叠加方式**，不是检测链路本身。

## 2. 结构差异

### A：CPU overlay

```text
V4L2 NV12
  → RGA 读取源帧并拷贝到 enc_buf
  → enc_buf NV12
  → CPU 画检测框
  → MPP H.264
```

- 编码路径多一次 RGA 拷贝；
- 需要一块 `enc_buf`；
- overlay 逻辑在 CPU 侧，绘制文字、图形和布局更灵活。

### B：MPP OSD

```text
V4L2 NV12
  → MPP 直接 import（编码路径零拷贝）
  → MPP 编码器内部 OSD
  → H.264
```

- 编码路径不需要额外的 V4L2 源帧拷贝；
- overlay 由 MPP 编码器内部完成；
- OSD 的区域数、palette、尺寸对齐和绘制能力受 MPP OSD 接口限制。

### 代码差异

两个 scheme 的大部分代码相同，差异集中在：

```text
src/ai/pipeline_manager.c
src/encoder/encoder_manager.c
src/encoder/mpp.c
src/overlay/overlay_manager.c
src/overlay/mpp_overlay.c
include/encoder_manager.h
include/overlay_manager.h
```

## 3. 性能结果

完整原始数据见 [performance.md](performance.md)。

### 视频/AI 运行指标（第 2 轮）

| 指标 | AI off | A | B |
|---|---:|---:|---:|
| 采集/编码 fps | 29.88 | 29.88 | 29.88 |
| 检测 fps | — | 9.99 | 9.99 |
| 推理平均 | — | 38.20 ms | 37.80 ms |
| MPP 输入拷贝 | 0 | 2.36 ms | 0 |
| overlay 滞后 | — | 116.01 ms | 117.21 ms |
| CPU 平均 | 16.37% | 29.69% | 28.78% |
| 温度平均 / 最高 | 51.2 / 54.4°C | 55.3 / 57.2°C | 55.8 / 57.2°C |
| RSS | 16.9 MB | 42.8 MB | 42.6 MB |
| `drop_full` | 0 | 0 | 0 |

### 端到端延时

| 轮次 | AI off | A | B |
|---|---:|---:|---:|
| 第 1 轮均值 / P95 | 384.72 / 444.55 ms | 395.32 / 454.00 ms | 369.38 / 445.00 ms |
| 第 2 轮均值 / P95 | 448.22 / 510.00 ms | 407.96 / 509.55 ms | 428.90 / 506.20 ms |

第 1 轮 B 更低，第 2 轮 A 更低，差异方向出现反转。

## 4. 结论

```text
1. B 的编码路径是零拷贝，A 在编码路径多一次 RGA 拷贝（实测 copy_avg≈2.36ms）。
2. A 的 CPU overlay 更灵活，B 的 MPP OSD 受接口和硬件能力限制。
3. 在当前 720p30、AI 10fps 测试中，两者都能保持视频链路运行，drop_full=0。
4. A/B 端到端延时没有稳定赢家，差异在几十毫秒量级，且测试条件未完全受控。
5. 因而不能简单说“B 一定更快”或“A 一定更快”，这是 overlay 灵活性与编码路径拷贝的工程权衡。
```

## 5. 适用场景

| 需求 | 更适合 |
|---|---|
| 复杂 overlay、文字/图形自由绘制 | A |
| 编码路径尽量少一次拷贝、结构简洁 | B |
| 当前原型的零拷贝编码路径 | B |
| 需要扩展 OSD 能力但不想动编码输入 | 需要评估 MPP OSD 限制后再决定 |

## 6. 数据与复现

- [第 1 轮性能数据](performance/data_1/)
- [第 2 轮性能数据](performance/data_2/)
- [延时分析 1](performance/delay_analysis_1.xlsx)
- [延时分析 2](performance/delay_analysis_2.xlsx)
- [性能与延时说明](performance.md)

测试条件：1280×720@30，H.264 4000kbps，GOP 30，RTSP 8554，VLC TCP，AI 检测约 10fps，每组约 40 分钟。
