# RK3568 第二次测试数据（AI off / A / B）

本目录保存最新三组运行数据。

| 目录 | 项目 | 方案/状态 | 来源目录 |
|---|---|---|---|
| `ai_off` | `10_project_mpp_osd` | AI 关闭，共同基线 | `ai_off_osd_20190214_181606` |
| `A_ai_on` | `7_project_add_ai` | A：RGA 拷贝到 enc_buf（MPP 输入）+ CPU 画框 | `ai_on_A_20190214_181249` |
| `B_ai_on` | `10_project_mpp_osd` | B：V4L2 → MPP 直连（零拷贝）+ MPP OSD | `ai_on_osd_20190214_181255` |

每组包含：

```text
metrics.csv
rk_cam.log
rk_cam.pid
res_*_proc.csv
res_*_threads.csv
res_*_ai.csv
res_*_meta.txt
```

测试条件：

```text
1280x720@30，4000 kbps，GOP 30，RTSP 8554/live
YOLOv8 RKNN，检测 10fps
VLC --rtsp-tcp --network-caching=300
```
