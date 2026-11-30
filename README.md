# RK3568 IP Camera

基于 **RK3568 / LubanCat-2N-V3** 的 IP 摄像头示例：V4L2 采集 → dmabuf 零拷贝 → MPP 硬件 H.264 编码 → live555 RTSP 推流，并附带运行指标、配置化和故障注入记录。

> 说明：2026-11-26 在摄像头热插拔故障注入过程中，OV8858 模组发生硬件损坏，相关测试已停止。仓库保留完整代码、文档和实验数据；后续验证需要更换摄像头模组。

---

## 特性

- **V4L2 mplane 采集**：NV12，支持 800×600 / 1280×720 / 1920×1080（取决于 sensor 模式）
- **dmabuf 零拷贝**：`VIDIOC_EXPBUF` 导出驱动 buffer，`mpp_buffer_import` 直接交给 MPP
- **MPP 硬件编码**：H.264，CBR，GOP 可配置
- **live555 RTSP**：H264 + SPS/PPS，支持 TCP 拉流、等 IDR、队列丢旧帧
- **设备抽象**：`VideoDevice` / `EncoderDevice` / `StreamDevice` 三层 manager
- **指标接口**：`/metrics` JSON + 自带 1 秒刷新的 HTML 仪表盘
- **配置化**：分辨率、帧率、码率、GOP、RTSP 端口、队列上限、HTTP 端口
- **故障恢复**：采集 3 秒无帧检测 → STREAMOFF/ON → 失败退出 → 看门狗重启
- **测试数据**：CPU/RSS/PSS、端到端延迟、内存泄漏修复、F1~F4 故障注入

---

## 架构

```
OV8858 (2-lane, 1632x1224@30)
   │ MIPI CSI
   ▼
rkisp → /dev/video0 (NV12, V4L2 mplane)
   │ VIDIOC_EXPBUF
   ▼
dmabuf fd ──► mpp_buffer_import ──► MPP/VEPU H.264
                                      │
                                      ▼
                              Annex-B NAL 拆分
                                      │
                              NalQueue（有界，丢旧帧）
                                      │
                              live555 H264VideoRTPSink
                                      │
                                      ▼
                              RTP/RTSP → 客户端
```

线程模型：

```
主线程：V4L2 采集 → MPP 编码 → push NAL → metrics_tick
MPP：   mpp_h264e 工作线程
live555：事件循环，doGetNextFrame 从队列取 NAL
HTTP：  /metrics 查询线程
```

---

## 实测结果

测试环境：RK3568 / Linux 4.19 / 720p30 / TCP / ffplay 或 ffmpeg 客户端。

| 指标 | 结果 |
|---|---|
| 采集/编码帧率 | 29.88 / 29.88 fps |
| 码率 | 约 3999 kbps |
| 端到端延迟（50 次） | 均值 **388.6 ms**，P50 400 ms，P95 **451 ms**，最大 500 ms |
| CPU（720p30 拉流） | **16.6%** 均值 / 17.8% 峰值（单核口径） |
| CPU（800×600 拉流） | 14.6% |
| CPU（720p30 无客户端） | 11.8%，live555 仅 0.75% |
| RSS / PSS（55 分钟长稳） | **4.03 MB / 3.14 MB**，仅 +0.46 / +0.31 MB |
| 队列深度 | 最大 1 |
| `drop_full` | 0 |
| 温度 | 51.8 ~ 53.1 °C |

### 内存泄漏修复

`mpp_encode()` 每帧 `mpp_frame_init()` 未配对 `mpp_frame_deinit()`：

| 指标 | 修复前（55 min） | 修复后（55 min） |
|---|---|---|
| RSS 增长 | +33.42 MB | +0.46 MB |
| PSS 增长 | +33.42 MB | +0.31 MB |
| 速率 | 0.602 MB/min | 0.002 MB/min |
| 每帧泄漏 | 约 353 字节 | ≈ 0 |

---

## 快速开始

### 1. 准备

- RK3568 开发板（LubanCat-2N-V3）
- Linux 4.19 BSP、OV8858 摄像头
- 交叉工具链：`aarch64-rockchip-linux-gnu-`
- Rockchip MPP 库（`librockchip_mpp.so*`）
- live555 源码（仓库已带源码，需交叉编译）

### 2. 放入 MPP 库

```bash
cp <SDK>/debian/binary/usr/lib/aarch64-linux-gnu/librockchip_mpp.so* mpp_lib/
```

`mpp_lib/` 不提交二进制，原因见 `NOTICE.md`。

### 3. 交叉编译 live555

```bash
cd live555
./genMakefiles linux
make -j4 CROSS_COMPILE=aarch64-rockchip-linux-gnu- \
     CC=aarch64-rockchip-linux-gnu-gcc \
     CXX=aarch64-rockchip-linux-gnu-g++ \
     AR=aarch64-rockchip-linux-gnu-ar
```

具体坑见 [docs/build.md](docs/build.md)。

### 4. 编译项目

```bash
export CROSS_COMPILE=aarch64-rockchip-linux-gnu-
make -j4
file rk_cam_rtsp
```

### 5. 部署运行

```bash
# 板子
cd /path/to/rk3568-ip-camera
export RK_METRICS_FILE=$PWD/data/metrics.csv
mkdir -p data

nohup ./rk_cam_rtsp > /tmp/demo.log 2>&1 &
echo $! > /tmp/demo.pid
```

### 6. 拉流

```bash
ffplay -rtsp_transport tcp -fflags nobuffer -flags low_delay -framedrop \
       rtsp://<board-ip>:8554/live
```

### 7. 看指标

浏览器：

```
http://<board-ip>:8080/
```

命令行：

```bash
curl http://<board-ip>:8080/metrics
```

---

## 配置

`config/rk_cam_rtsp.conf`：

```ini
width=1280
height=720
fps=30
bitrate=4000000
gop=30

rtsp_port=8554
stream_name=live
queue_max=10

metrics_port=8080
```

修改后重启程序即可，不需要重新编译。详见 [docs/metrics_config.md](docs/metrics_config.md)。

---

## 故障注入

2026-11-26 在 `6_faultDetection` 上完成 F1~F4：

| ID | 故障 | 结果 |
|---|---|---|
| F1 | 杀客户端 | **通过**：fd 23→20→23，重连正常 |
| F2 | 客户端冻结 | 服务端通过；ffplay 时钟不恢复，ffmpeg `frame=` 继续 |
| F3 | 断网 10s | **通过**：队列满、`drop_noconsumer=0`、解封自愈 |
| F4 | 拔摄像头 | 应用层通过；驱动/传感器链路失败，需断电恢复 |

F4 细节：[docs/f4_analysis.md](docs/f4_analysis.md)  
完整矩阵：[docs/fault_matrix.md](docs/fault_matrix.md)

---

## 仓库结构

```
rk3568-ip-camera/
├─ include/            # 公共头文件
├─ src/
│  ├─ video_capture/   # V4L2 mplane + dmabuf
│  ├─ encoder/         # MPP 编码
│  ├─ stream/          # live555 推流
│  ├─ common/          # metrics / config / HTTP
│  └─ app/             # main
├─ config/             # 运行配置
├─ scripts/            # 资源采样、快照、看门狗
├─ live555/            # vendored live555 源码（LGPL）
├─ mpp_include/        # Rockchip MPP 头文件
├─ mpp_lib/            # 放置 librockchip_mpp.so（不提交）
├─ docs/               # 架构、构建、指标、故障注入
├─ data/               # 精简测试数据
└─ README.md
```

---

## 文档

- [架构与数据流](docs/architecture.md)
- [交叉编译与部署](docs/build.md)
- [配置与指标接口](docs/metrics_config.md)
- [性能与长稳数据](docs/benchmark.md)
- [故障注入矩阵](docs/fault_matrix.md)
- [F4 拔摄像头分析](docs/f4_analysis.md)
- [排障笔记](docs/troubleshooting.md)

---

## 已知限制

- **CSI 不支持带电拔插**：测试中热插拔导致模组损坏，必须断电插拔
- F3 只完成约 10 秒断网；30 秒长断网未形成干净窗口
- 未做 24 小时长稳
- 单客户端；多客户端需要 per-client source
- 音频、录像、NPU 未接入
- 驱动层热插拔复位未实现，F4 依赖 reboot

---

## License

本项目原创代码使用 MIT License，见 [LICENSE](LICENSE)。  
live555 使用 LGPL 2.1，见 `live555/COPYING`；Rockchip MPP 头文件/库版权归 Rockchip，见 [NOTICE.md](NOTICE.md)。
