# 架构与数据流

## 1. 硬件拓扑

```
OV8858 (I2C 0x36, 2-lane MIPI)
   │
   ▼
rkisp-vir0 (ISP)
   │  /dev/video0
   ▼
RK3568 VEPU (MPP H.264 encoder)
   │
   ▼
以太网 / USB RNDIS → RTSP 客户端
```

- sensor 模式：1632×1224@30（2×2 binning，2-lane）
- ISP 输出：1280×720 NV12
- 编码：H.264 High，CBR，GOP 30

## 2. 软件分层

```
app/main.c
  ├─ video_capture_manager.c  → v4l2_mplane_dma.c
  ├─ encoder_manager.c        → mpp.c
  ├─ stream_manager.c         → live555_stream.cpp
  ├─ common/config.c
  ├─ common/metrics.c
  └─ common/http_metrics.c
```

三层设备接口：

```c
typedef struct VideoDevice {
    char *name;
    void *p_priv;
    int  (*init)(...);
    int  (*start)(...);
    int  (*capture)(...);
    int  (*release)(...);
    int  (*stop)(...);
    void (*close)(...);
    struct VideoDevice *next;
} VideoDevice;
```

`EncoderDevice`、`StreamDevice` 同理。  
上层只认接口，底层可以替换。

## 3. 零拷贝链路

```
VIDIOC_QUERYBUF
  → planes[p].length
  → VIDIOC_EXPBUF
  → dmabuf fd
  → mpp_buffer_import(MPP_BUFFER_TYPE_EXT_DMA)
  → mpp_frame_set_buffer
  → encode_put_frame
```

关键点：

- 驱动分配 buffer，用户态只拿 dmabuf fd
- 每个 fd 只 import 一次，缓存在 `MppEnc.slots[]`
- 编码完成后才 `VIDIOC_QBUF`，避免 ISP 覆盖正在编码的内存
- `ver_stride = height = 720`，不是 16 对齐后的 736；V4L2 `bytesused` 才是真实数据长度

## 4. 线程模型

| 线程 | 职责 |
|---|---|
| main | `video_capture` → `encoder_encode` → `metrics_tick` |
| MPP worker | `mpp_h264e_*`，硬件编码 |
| live555 | 事件循环、`doGetNextFrame`、RTP 发送 |
| HTTP | `accept`、`/metrics`、JSON |

### 队列

`NalQueue` 是 `std::deque<Nal>` + mutex：

- 上限由 `queue_max` 配置
- 满时 `pop_front()` 丢最旧，保证延迟有界
- `push` 返回是否丢帧，用于 `metrics_drop_full`
- `pop` 空时返回 false，`NalSource` 置 `fWaiting=true`，等 `triggerEvent`

### 唤醒

`parse_annexb` 入队后：

```cpp
p.sched->triggerEvent(p.dataEvent, &p);
```

live555 事件循环里 `onDataEvent` 调 `notifyData()`，如果 source 在等就 `deliverOne()`。

## 5. NAL 与 IDR

- `parse_annexb` 按起始码拆 NAL
- 缓存 SPS(7)/PPS(8)
- 只推送 1/5/7/8
- 新客户端 `fNeedKeyFrame=true`：丢弃 P，等待 IDR(5)
- SPS/PPS 先放行，避免解码器缺参数

## 6. 指标与配置

```
config_load_default()
  ├─ 默认值
  ├─ RK_CAM_CONFIG
  └─ ./config/rk_cam_rtsp.conf

metrics_init() → metrics.csv 表头
http_metrics_start(metrics_port) → 0.0.0.0:8080
```

`metrics_tick` 每 5 秒：

- 读原子计数器
- 算区间 fps/kbps
- 写 CSV
- 更新速率缓存

HTTP 线程：

- `GET /` → HTML 仪表盘（JS 每秒 fetch）
- `GET /metrics` → JSON 快照

## 7. 采集假死恢复

`v4l2_capture` 连续 3 秒 `poll` 超时/`POLLERR`：

```
STREAMOFF
  → 300ms
  → 重新 QBUF 所有 buffer
  → STREAMON
  → 2 秒内等帧
      → 有帧：恢复
      → 无帧：返回 -1
```

返回 -1 后：

- `main` 退出码 2
- `rk_cam_watchdog.sh` 重启进程
- 连续 3 次失败可配置 `reboot`

不在应用内 close/reopen，因为重新 `REQBUFS` 会换 dmabuf fd，而 MPP 已经 import 旧 fd。

## 8. 生命周期

```
config_load_default
stream_system_init/start
video_capture_system_init
encoder_system_init
video_capture_start
metrics_init
http_metrics_start

loop:
  q = stream_queue_depth
  metrics_tick(q)
  video_capture
  metrics_cap
  encoder_encode
  video_release

http_metrics_stop
encoder_system_end
video_capture_end
stream_system_end
metrics_close
```
