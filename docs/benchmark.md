# 性能与长稳数据

## 1. 测试环境

| 项 | 值 |
|---|---|
| 平台 | RK3568 / LubanCat-2N-V3 |
| 内核 | Linux 4.19.232 |
| 摄像头 | OV8858，2-lane，1632×1224@30 |
| 输出 | 1280×720@30，H.264 CBR，RTSP/TCP |
| 客户端 | ffplay / ffmpeg -f null |
| 采样 | 5 秒一次，resource_monitor.sh |

CPU 口径：**100% = 一个核**，RK3568 为 4×A55。

## 2. 资源基线（5 分钟）

| 场景 | CPU 均值/峰值 | 主线程 | live555 | MPP | RSS 起→止 | fd | 温度 |
|---|---|---|---|---|---|---|---|
| 720p30 无客户端 | 11.77% / 12.40% | 9.38% | 0.75% | 1.64% | 3.67→6.77 MB | 20 | 52.0/53.1°C |
| 720p30 1 客户端 | 16.63% / 17.20% | 10.51% | 4.52% | 1.57% | 3.71→6.80 MB | 23 | 51.6/52.5°C |
| 800×600 1 客户端 | 14.63% / 17.49% | 8.92% | 3.89% | 1.72% | 3.86→6.96 MB | 23 | 51.4/51.9°C |

> 这一组 RSS 上升是当时尚未修复的 `mpp_frame_init` 泄漏，不是最终值。

## 3. 内存泄漏修复

`mpp_encode()` 每帧 `mpp_frame_init()` 未 `mpp_frame_deinit()`。

| 指标 | 修复前（55 min） | 修复后（55 min） |
|---|---|---|
| RSS 起/止 | 3.84 → 37.26 MB | 3.57 → 4.03 MB |
| PSS 起/止 | 3.14 → 36.56 MB | 2.83 → 3.14 MB |
| 增长 | +33.42 MB | +0.46 MB |
| 速率 | 0.602 MB/min | 0.002 MB/min |
| 线性拟合 | R² = 0.99994 | 基本走平 |
| 每帧 | 约 353 字节 | ≈ 0 |

修复后第 5 分钟起 RSS/PSS 完全走平，直到第 55 分钟。

## 4. 端到端延迟

50 次样本，方法：平板毫秒秒表与摄像头同框拍照，读数差 = 平板时间 − 回传时间。包含 ffplay 客户端缓存。

| 样本 | 均值 | P50 | P90 | P95 | P99 | 最大 |
|---|---|---|---|---|---|---|
| 50 | 388.6 ms | 400 ms | 431 ms | 451 ms | 480 ms | 500 ms |

- 78% ≤ 400 ms
- 94% ≤ 450 ms
- 标准差约 43 ms
- 均值 95% 置信区间：376.7 ~ 400.5 ms

## 5. 流指标（55 分钟，修复后）

| 指标 | 值 |
|---|---|
| 采集帧率 均值/最小/最大 | 29.88 / 29.85 / 29.89 fps |
| 码率均值 | 3999 kbps |
| 队列最大 | 1 |
| `drop_full` | 0 |
| `drop_wait_idr` | 16（连接瞬间） |
| 客户端连接后 `sent_fps` | 29.85 |
| RSS/PSS | 4.03 / 3.14 MB |
| CPU | 16.62% / 17.78% |
| 温度 | 51.8 / 53.1°C |

## 6. 数据文件

```
data/metrics/test720p_30fp_nopull.csv
data/metrics/test720p_30fp_pull.csv
data/metrics/test720p_30fp_pull_15min.csv

data/analysis/benchmark.xlsx
data/analysis/summary.md
data/analysis/summary.csv
data/analysis/threads_summary.csv
data/analysis/rss_timeline.csv
data/analysis/latency_summary.md
data/analysis/latency_samples.csv
data/analysis/soak_60min.md
data/analysis/soak_60min_fixed.md
```

## 7. 测量方法

- 资源：`scripts/resource_monitor.sh` 每 5 秒采样 `/proc/<pid>`
- 延迟：秒表同框，50 次，人工读数
- 长稳：55 分钟，PSS/RSS 线性拟合
- 流指标：`metrics.csv` 5 秒一行

## 8. 注意

- 延迟包含 ffplay 约 200~300 ms 缓存
- CPU 是单核百分比，不是整机 4 核占比
- `sent` 是交给 live555 的 NAL 数，不是网卡 RTP 包数
- 55 分钟不等于 24 小时长稳
- 数据来自 2026-11，摄像头模组后续损坏，未做 24h
