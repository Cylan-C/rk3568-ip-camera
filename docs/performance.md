# 性能与延时数据

本目录保留了两轮 AI off / A / B 测试的原始指标和端到端延时分析。数据来源是板端运行期间的 `metrics.csv`、`resource_monitor` 采样，以及用手机/平板拍摄的延时照片统计。

> 测试条件：RK3568 / Linux 4.19.232 / 1280×720@30 / H.264 4000kbps / GOP 30 / RTSP 8554 / VLC TCP（`--network-caching=300`） / 约 40 分钟。  
> 测试组不是同一时段连续采集，环境和客户端状态未完全受控，A/B 的小差异只能作为参考，不能当作严格因果结论。

## 目录

```text
docs/performance/
├─ data_1/                         # 第 1 轮：AI off / A / B
├─ data_2/                         # 第 2 轮：AI off / A / B
├─ delay_analysis_1.xlsx            # 第 1 轮端到端延时统计
├─ delay_analysis_2.xlsx            # 第 2 轮端到端延时统计
└─ delay_comparison_1.png           # 第 1 轮延时对比图
```

每轮原始数据目录包含：

```text
metrics.csv                 应用 5 秒统计：fps、码率、队列、丢帧、检测、CPU、温度
rk_cam.log                  应用运行日志
res_*_proc.csv              进程级 CPU/RSS/fd/temp/freq
res_*_threads.csv           线程级 CPU
res_*_ai.csv                AI/队列/延迟字段
res_*_meta.txt              resource_monitor 元信息
```

## 运行指标

以下为两轮测试在稳定阶段（启动后 60 秒以后）的汇总。`infer`、`copy`、`overlay` 取自应用 metrics；CPU、温度、RSS、fd 取自 resource_monitor。

### 第 2 轮 `data_2`

| 指标 | AI off | A（CPU overlay） | B（MPP OSD） |
|---|---:|---:|---:|
| 采集 / 编码 fps | 29.88 | 29.88 | 29.88 |
| 检测 fps | — | 9.99 | 9.99 |
| 推理平均 | — | 38.20 ms | 37.80 ms |
| MPP 输入拷贝 | 0 | 2.36 ms | 0 |
| overlay 滞后 | — | 116.01 ms | 117.21 ms |
| CPU 平均 | 16.37% | 29.69% | 28.78% |
| 温度平均 / 最高 | 51.2 / 54.4°C | 55.3 / 57.2°C | 55.8 / 57.2°C |
| RSS | 16.9 MB | 42.8 MB | 42.6 MB |
| fd | 28 | 35 | 35 |
| `drop_full` | 0 | 0 | 0 |
| `detect_fail` | 0 | 0 | 0 |
| `v4l2_timeout` | 0 | 0 | 0 |

### 第 1 轮 `data_1`

| 指标 | AI off | A（CPU overlay） | B（MPP OSD） |
|---|---:|---:|---:|
| 采集 / 编码 fps | 29.88 | 29.88 | 29.88 |
| 检测 fps | — | 9.99 | 9.99 |
| 推理平均 | — | 36.89 ms | 37.46 ms |
| MPP 输入拷贝 | 0 | 2.36 ms | 0 |
| overlay 滞后 | — | 115.09 ms | 116.93 ms |
| CPU 平均 | 16.23% | 28.38% | 28.26% |
| 温度平均 / 最高 | 50.7 / 51.9°C | 53.7 / 55.0°C | 50.9 / 53.1°C |
| RSS | 5.3 MB | 42.9 MB | 42.5 MB |
| fd | 28 | 35 | 35 |
| `drop_full` | 0 | 0 | 0 |
| `detect_fail` | 0 | 0 | 0 |
| `v4l2_timeout` | 0 | 0 | 0 |

## 端到端延时

统计方法：以平板显示的现实时间与 RK3568 画面内时间做差，每组 50 个有效样本。

| 轮次 | 组别 | 均值 | P95 | 最大 |
|---|---|---:|---:|---:|
| 1 | AI off | 384.72 ms | 444.55 ms | 452 ms |
| 1 | A | 395.32 ms | 454.00 ms | 460 ms |
| 1 | B | 369.38 ms | 445.00 ms | 447 ms |
| 2 | AI off | 448.22 ms | 510.00 ms | 559 ms |
| 2 | A | 407.96 ms | 509.55 ms | 555 ms |
| 2 | B | 428.90 ms | 506.20 ms | 556 ms |

## 结论

```text
1. AI 开启后，采集/编码帧率仍约 29.88fps，测试窗口内 drop_full=0。
2. AI 线程约 10fps，单次推理约 38ms，没有阻塞视频编码/推流路径。
3. AI 开启的主要成本是 CPU、温度和内存，而不是必然增加视频传输延时。
4. A/B 的端到端延时没有稳定赢家：
   第 1 轮 B 更低，第 2 轮 A 更低，差异在几十毫秒量级。
5. A/B 的 overlay 滞后都在 116ms 左右，差异不来自检测框滞后本身。
```

## 解读边界

- 两轮测试不是同条件、同时段连续测量，A/B 的毫秒级差异不能直接归因为方案架构；
- 延时照片统计受拍摄时间、客户端缓存、屏幕刷新影响；
- `overlay_lag` 是“检测结果相对源帧”的滞后，不是端到端延时；
- 当前数据可证明链路在测试窗口内保持运行，不构成 24 小时长稳结论。

原始 Excel 与图表：

- [延时分析 1](performance/delay_analysis_1.xlsx)
- [延时分析 2](performance/delay_analysis_2.xlsx)
- [第 1 轮延时对比图](performance/delay_comparison_1.png)
