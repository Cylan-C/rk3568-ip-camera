# 测试数据

## metrics/

`metrics.csv` 格式的 5 秒采样：

| 文件 | 场景 |
|---|---|
| `test720p_30fp_nopull.csv` | 720p30，无客户端 |
| `test720p_30fp_pull.csv` | 720p30，1 客户端 |
| `test720p_30fp_pull_15min.csv` | 720p30，15 分钟拉流 |
| `test720p_30fp_pull_2.csv` | 第二次拉流 |

字段含义见 [`docs/metrics_config.md`](../docs/metrics_config.md)。

## analysis/

| 文件 | 内容 |
|---|---|
| `benchmark.xlsx` | 资源/线程/流指标/长稳汇总 |
| `summary.md` / `summary.csv` | 资源基线分析 |
| `threads_summary.csv` | 线程级 CPU |
| `rss_timeline.csv` | RSS 时间线 |
| `latency_summary.md` | 50 次端到端延迟 |
| `latency_samples.csv` | 延迟原始样本 |
| `soak_60min.md` | 泄漏复现 |
| `soak_60min_fixed.md` | 修复后长稳 |

## 未提交的数据

以下数据体积大或含个人环境信息，不放入仓库：

- 延迟测试的 50 张手机截图（约 57 MB）
- 原始 `摄像头回传延时测试记录.xlsx`（内嵌图片）
- 完整 `demo.log` / `dmesg` 原始日志

需要时可按 `docs/benchmark.md` 的方法重新采集。

## 设备状态说明

2026-11-26 摄像头热插拔测试中模组损坏，之后未继续采集新数据。仓库中的 720p30 数据来自损坏前。
