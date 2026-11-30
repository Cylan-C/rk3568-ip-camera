# 故障注入矩阵（6_faultDetection）

日期：2026-11-26  
程序：`rk_cam_rtsp`（V4L2 + MPP + live555）  
场景：720p30（1280×720@30）、TCP、ffplay/ffmpeg 客户端  
数据目录：`data/fault_20261126/`

---

## 1. 基线与判定口径

| 项 | 无客户端 | 有客户端 |
|---|---|---|
| `cap` | 150 / 5s（29.87fps） | 150 / 5s |
| `fd` | 20 | 23 |
| 线程数 | 3 | 3 |
| `q` | 0 | 0~1 |
| `drop_full` | 0 | 0 |
| `drop_noconsumer` | 150（无消费者） | 0 |

判定原则：

- **服务端是否正常**：看板子进程、`q`、`drop_full`、`drop_noconsumer`，以及独立 `ffmpeg -f null` 的 `frame=` 是否继续增长。
- **客户端是否恢复**：看播放器画面/连接，不能反推服务端。
- **一次只注入一个故障**，先记录现状再改代码。

---

## 2. 矩阵总表

| ID | 故障 | 注入方式 | 预期 | 实际结果 | 结论 |
|---|---|---|---|---|---|
| F1 | 杀客户端 | VM `kill -9 ffplay` | 会话回收，可重连 | fd 23→20→23，进程存活，重连正常 | **通过** |
| F2 | 客户端冻结 | `kill -STOP` 3s/20s → `-CONT` | 队列有界，不崩 | 3s：`drop_full=5`、`drop_noconsumer=0`；20s：会话断开 | **服务端通过，ffplay 不恢复** |
| F3 | 断网 | VM `iptables` 封 8554 源端口 | 队列满、丢帧、可恢复 | 10s：`drop_full=139/156`、`drop_noconsumer=0`，解封自愈 | **短时通过；30s 未完成** |
| F4 | 拔摄像头 | 运行中拔 CSI FPC，5s 后插回 | 不崩，10s 内恢复 | 进程存活但 cap→0；插回不恢复；重启程序不可靠；reboot 恢复 | **应用层通过，驱动/传感器链路失败** |
| F5 | 启动前无摄像头 | 拔掉后启动，再插 | 不崩，插上能出图 | 未执行 | 未测 |
| F6 | 连续 10 次 | 循环 F1+F4 | 无泄漏、恢复不变慢 | 未执行 | 未测 |
| F7 | 30 分钟混合 | 随机 F1/F3 | RSS/fd 稳定 | 未执行 | 未测 |

---

## 3. F1：杀客户端

### 注入

```bash
# 虚拟机
ffplay -rtsp_transport tcp -fflags nobuffer -flags low_delay \
       rtsp://192.168.137.2:8554/live &
kill -9 $(pgrep -f "ffplay.*8554")
```

### 观察

| 项 | 结果 |
|---|---|
| 杀之前 | `fd=23`，`cap=150` |
| 杀之后 | `fd=20`，`ss` 里 8554 连接消失 |
| 进程 | `Sl`，PID 不变 |
| 重连 | `fd` 回到 23，`ss` 出现 `ESTAB` |

### 结论

**通过。** live555 会话能回收，没有 fd/线程泄漏；重连正常（未精确计时）。

---

## 4. F2：客户端冻结

### 4.1 冻结 3 秒

```bash
PID=$(pgrep -f "ffplay.*8554")
kill -STOP $PID
sleep 3
kill -CONT $PID
```

板子 metrics：

```
...,145,145,5,0,1,...   # sent=145, drop_full=5, q=1
```

| 项 | 结果 |
|---|---|
| `drop_full` | 5（约 0.17s） |
| `drop_noconsumer` | 0（客户端 TCP 还在） |
| `q` | 1 |
| 服务端 | 存活，`cap/enc` 仍 150 |

### 4.2 冻结 20 秒

| 项 | 结果 |
|---|---|
| `drop_full` | 43 |
| `drop_noconsumer` | 150（会话已断） |
| ffplay | 恢复后 `M-V` 线性增长、`vq=0`、画面冻结 |

### 4.3 关键判断

- 独立 `ffmpeg -f null` 在 ffplay 冻结期间 `frame=` 继续增长。
- 说明**服务端和流正常**；卡住的是 ffplay 的视频时钟/显示恢复。
- 重启 ffplay 后正常。

### 结论

**服务端通过；ffplay 客户端不恢复。**  
判据应以 `ffmpeg` 的 `frame=` 为准，不以 ffplay 画面为准。

---

## 5. F3：断网

### 5.1 正确注入

```bash
sudo iptables -I INPUT 1 -p tcp -m tcp --sport 8554 -j DROP
sleep 30
sudo iptables -D INPUT -p tcp -m tcp --sport 8554 -j DROP
```

> 关键：规则要插到 INPUT 第 1 条；删除时必须带 `-m tcp`，否则删不掉。

### 5.2 有效数据（约 10 秒）

| 时间 | sent | drop_full | drop_noconsumer | q |
|---|---|---|---|---|
| 3278491 | 150 | 0 | 0 | 1 |
| 3283512 | 148 | 139 | 0 | 0 |
| 3288532 | 147 | 156 | 0 | 0 |
| 3293554 | 150 | 0 | 0 | 1 |

结论：

- 队列满后大量 `drop_full`
- `drop_noconsumer=0`：客户端 TCP 仍连着
- 解封后 `sent=150`、`q=1`，自愈

### 5.3 未完成部分

- 30 秒长断网多次测试未形成干净窗口：规则生效时间/客户端状态错位。
- 物理拔 USB 网线受 NFS 影响，未采用。
- 因此只对“约 10 秒断网可自愈”下结论。

### 结论

**短时断网通过；30 秒长断网未完成。**

---

## 6. F4：拔摄像头

### 6.1 时间线

| 阶段 | cap | 进程 | fd/线程 | dmesg |
|---|---|---|---|---|
| 拔之前 | 150/150，29.87fps，累计 2955 帧 | PID 1101，`Sl` | 23 / 3 | `ov8858_s_stream on: 1, 1632x1224@30` |
| 拔掉后 | 34 → 0 | PID 1101 仍存活 | 23 / 3 | MIPI error packet 刷屏 |
| 插回后 | 仍 0 | PID 1101 仍存活 | 23 / 3 | 无新的 `s_stream on:1` |
| 重启程序 | 仍 0 | 新进程 | 19 / 3 | `s_stream on:1` 但 `start stream failed while write regs` |
| 断电重启 | 150 | 新进程 | 23 / 3 | 恢复正常 |

### 6.2 应用层修复后的行为

应用增加状态机后，拔掉摄像头 3 秒：

```
capture: no frame for 3000 ms, recovering...
VIDIOC_STREAMON: Input/output error
capture: STREAMON failed
capture: recovery failed, fatal
capture fatal after recovery, exit for watchdog restart
```

- 3 秒检测到假死
- 执行 `STREAMOFF → 300ms → 重新 QBUF → STREAMON`
- `STREAMON` 返回 `EIO`
- 进程退出 `rc=2`
- 看门狗识别并重启

### 6.3 分层定性

| 层 | 结论 | 说明 |
|---|---|---|
| 应用层 | **通过** | 检测、恢复尝试、退出 rc=2、看门狗 |
| V4L2/驱动层 | **失败** | `STREAMON` EIO；ov8858 写寄存器失败；rkisp 停流超时 |
| 传感器/CSI | **未恢复** | 热插拔后无法重建流，需断电/reboot |
| 最终恢复方式 | 断电/reboot | 重启后 cap 回到 150 |

> 详见 `docs/f4_analysis.md`。

---

## 7. 代码修复

### 7.1 采集假死状态机

`src/video_capture/v4l2_mplane_dma.c`：

- 连续 3 秒 `poll` 超时/`POLLERR` → `v4l2_recover()`
- `STREAMOFF` → 等 300ms → 重新 QBUF 所有 buffer → `STREAMON`
- 2 秒内无帧 → 返回 -1
- 不 `close/reopen`，避免换 dmabuf fd（MPP 已 import 旧 fd）

### 7.2 main 退出码

`src/app/main.c`：

- 采集致命失败：`exit_code = 2`
- 编码失败：`exit_code = 3`
- 正常/Ctrl+C：`0`
- `return exit_code`

之前 `return 0` 会让看门狗误判为正常退出。

### 7.3 看门狗

`scripts/rk_cam_watchdog.sh`：

- 异常退出自动重启
- 连续失败 N 次（默认 3）可选 `reboot`
- `ALLOW_REBOOT=0` 只提示，不重启
- 跑满 30 秒再挂，不计失败次数

---

## 8. 经验与教训

1. **服务端和客户端要分开判**：ffplay 画面停住不等于推流断了，最终以 `ffmpeg -f null` 的 `frame=` 为准。
2. **`kill -STOP` 会冻结整个进程**，包括时钟/显示线程；恢复后 ffplay 可能永远不恢复，这不是服务端问题。
3. **iptables 删除要带 `-m tcp`**：内核实际规则是 `-p tcp -m tcp --sport 8554`，少了 `-m tcp` 删不掉。
4. **CSI 不支持带电拔插**：热插拔可能打火/闩锁，某次尝试中模组发热、异响，测试终止；后续必须断电插拔。
5. **应用层只能发 ioctl**：`STREAMON` 返回 EIO 时，问题已经在驱动/传感器，应用无法复位。
6. **看门狗要能区分退出码**：`return 0` 会让它不重启；必须让致命错误返回非 0。
7. **数据要落到本地或固定路径**：`RK_METRICS_FILE` 指定 metrics 路径，避免 cwd 混淆和复制错文件。

---

## 9. 证据

```
docs/evidence/f1_baseline.png
docs/evidence/f4_before.png
docs/evidence/f4_unplug.png
docs/evidence/f4_replug.png
```
