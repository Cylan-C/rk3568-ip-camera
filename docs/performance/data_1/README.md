# RK3568 AI off / A / B 性能测试数据

本目录保存三组完整运行数据：AI 关闭共同基线、方案 A 开启 AI、方案 B 开启 AI。

## 目录说明

| 目录 | 项目 | 方案/状态 | 主要数据 |
|---|---|---|---|
| `ai_off` | `10_project_mpp_osd` | AI 关闭，共同基线 | 应用 metrics、应用日志、resource_monitor 输出 |
| `A_ai_on` | `7_project_add_ai` | A：RGA 拷贝到 enc_buf（MPP 输入）+ CPU 画框 | 应用 metrics、应用日志、resource_monitor 输出 |
| `B_ai_on` | `10_project_mpp_osd` | B：V4L2 → MPP 直连（零拷贝）+ MPP OSD | 应用 metrics、应用日志、resource_monitor 输出 |

检测路径 A/B 相同：V4L2 dmabuf 零拷贝交给 RGA，RGA 做 letterbox 后交给 RKNN。

## 来源路径

```text
ai_off:
  /home/lubancat/My_Practice/rk3568_practice/RK_rknn_Project/10_project_mpp_osd/data/ai_off_osd_20190214_184530

A_ai_on:
  /home/lubancat/My_Practice/rk3568_practice/RK_rknn_Project/7_project_add_ai/data/ai_on_A_20190214_181700

B_ai_on:
  /home/lubancat/My_Practice/rk3568_practice/RK_rknn_Project/10_project_mpp_osd/data/ai_on_osd_20190214_181415
```

## 文件说明

```text
metrics.csv                 应用自身 5 秒统计：fps、码率、队列、丢帧、检测、CPU、温度等
rk_cam.log                  应用运行日志
rk_cam.pid                  对应运行 PID
res_*_proc.csv              resource_monitor 进程级 CPU/RSS/fd/temp/freq
res_*_threads.csv           resource_monitor 线程级 CPU
res_*_ai.csv                /metrics 轮询的 AI/队列/延迟字段
res_*_meta.txt              resource_monitor 元信息
```

## 测试条件

```text
分辨率：1280x720@30
码率目标：4000 kbps
GOP：30
RTSP：8554/live
检测模型：yolov8n_rga.rknn
检测频率：10fps
RTSP 客户端：VLC，--network-caching=300
```

## 时长

```text
ai_off ：约 38.2 分钟
A_ai_on：约 40 分钟
B_ai_on：约 40 分钟
```
