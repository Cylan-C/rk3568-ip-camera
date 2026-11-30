# 配置与指标接口

在 `6_faultDetection` 基础上增加：

1. `/metrics` HTTP 指标接口
2. INI 配置文件，改分辨率/码率/GOP/端口不用重编

---

## 1. 配置

文件：`config/rk_cam_rtsp.conf`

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

| 键 | 含义 | 默认 |
|---|---|---|
| `width` / `height` | 采集/编码分辨率 | 1280×720 |
| `fps` | 帧率 | 30 |
| `bitrate` | 编码码率 | 4000000 |
| `gop` | I 帧间隔 | 30 |
| `rtsp_port` | RTSP 端口 | 8554 |
| `stream_name` | URL 路径 | live |
| `queue_max` | NAL 队列上限 | 10 |
| `metrics_port` | HTTP 指标端口 | 8080 |

### 配置语法

- 数字按**十进制**解析（`080` 就是 80，不是八进制）
- 支持行内注释：`width=1280   # 720p`
- `stream_name` 可以加引号：`stream_name="live"`
- `stream_name` 不能包含空格、`/`、`?`、`#`、`%`、`&`
- 未知 key 只警告，不退出
- 非法值直接报错退出，例如 `width=0`

读取顺序：

1. `RK_CAM_CONFIG` 环境变量
2. 当前目录下的 `config/rk_cam_rtsp.conf`
3. 都没有 → 使用默认值

非法值会打印具体错误并退出，不会带着错误配置启动。

---

## 2. 运行

```bash
cd /path/to/rk3568-ip-camera

export RK_METRICS_FILE=/path/to/rk3568-ip-camera/data/metrics.csv
mkdir -p data

nohup ./rk_cam_rtsp > /tmp/demo.log 2>&1 &
echo $! > /tmp/demo.pid
```

日志里应出现：

```
config: loaded config/rk_cam_rtsp.conf (1280x720@30, ...)
stream: rtsp://<board-ip>:8554/live
http: metrics on 0.0.0.0:8080/metrics
```

---

## 3. 指标接口

### 3.1 自动刷新仪表盘（推荐）

浏览器打开：

```
http://192.168.137.2:8080/
```

页面每秒自动 `fetch('/metrics')`，不需要手动刷新。  
显示 Capture/Encode/Send FPS、码率、队列、累计计数和 drop 计数。

### 3.2 原始 JSON

```bash
curl http://192.168.137.2:8080/metrics
```

示例：

```json
{
  "uptime_ms": 1032,
  "cap": 2,
  "enc_pkt": 1,
  "enc_bytes": 1000,
  "enq": 1,
  "sent": 1,
  "sent_bytes": 900,
  "drop_full": 1,
  "drop_noconsumer": 0,
  "drop_wait_idr": 0,
  "q": 3,
  "enc_kbps": 0.0,
  "sent_kbps": 0.0,
  "cap_fps": 0.00,
  "enc_fps": 0.00,
  "sent_fps": 0.00
}
```

注意：

- `cap` 是帧，`enc_pkt` 是包，`enq/sent/drop` 是 NAL
- `enc_kbps/sent_kbps` 和三个 `fps` 是最近一个 5 秒区间的值；启动不足 5 秒时为 0
- `q` 是最近一次 `metrics_tick` 采到的队列深度

---

## 4. 改配置不重编

例如改 720p30 → 1080p15：

```ini
width=1920
height=1080
fps=15
bitrate=6000000
gop=15
```

重启程序：

```bash
kill -INT $(cat /tmp/demo.pid)
sleep 2
nohup ./rk_cam_rtsp > /tmp/demo.log 2>&1 &
echo $! > /tmp/demo.pid
```

确认：

```bash
tail -n 20 /tmp/demo.log
# set format ok: 1920 x 1080
# mpp: ... 1920x1080 ...
curl http://192.168.137.2:8080/metrics
```

---

## 5. 代码位置

| 文件 | 作用 |
|---|---|
| `include/config.h` / `src/common/config.c` | INI 解析、默认值、校验 |
| `include/metrics.h` / `src/common/metrics.c` | 计数器、CSV、快照、JSON |
| `include/http_metrics.h` / `src/common/http_metrics.c` | 极简 HTTP 线程 |
| `src/app/main.c` | 加载配置、启动 HTTP、串联模块 |
| `include/stream_manager.h` | `StreamConfig.queue_max` |
| `src/stream/live555_stream.cpp` | `NalQueue::set_max()`，按配置改队列 |

---

## 6. 验证

```bash
# 配置是否被读取
grep "config: loaded" /tmp/demo.log

# 指标是否可用
curl -s http://192.168.137.2:8080/metrics

# 队列上限是否生效
curl -s http://192.168.137.2:8080/metrics | grep -o '"q":[0-9]*'
```

用 `ab`/`curl` 连续请求也可以，HTTP 线程每次 accept 一个连接，处理完就关。
