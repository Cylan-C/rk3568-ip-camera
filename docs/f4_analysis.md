# F4 拔摄像头：现象、定位与定性

日期：2026-11-26  
程序：`rk_cam_rtsp`（V4L2 + MPP + live555）  
平台：RK3568 / LubanCat-2N-V3 / Linux 4.19  
摄像头：OV8858，2-lane，1632×1224@30  
输出：1280×720@30，H.264，RTSP

---

## 1. 测试目的

验证运行中拔掉 CSI 摄像头后：

1. 应用是否会崩溃；
2. 是否会静默假死；
3. 插回后能否自动恢复；
4. 如果不能，失败发生在应用层、驱动层还是硬件层。

---

## 2. 测试步骤

1. 正常启动程序，确认 `cap=150`、29.87fps；
2. 记录 PID、fd、线程数、dmesg 基线；
3. 运行中拔掉 CSI FPC；
4. 观察进程、日志、metrics、dmesg；
5. 5 秒后插回；
6. 观察是否自动恢复；
7. 尝试重启程序；
8. 仍不恢复则断电/reboot。

---

## 3. 时间线与数据

| 阶段 | 时间 | cap | 进程 | fd/线程 | dmesg |
|---|---|---|---|---|---|
| 拔之前 | 18:20:08 | 150/150，29.87fps | PID 1101，`Sl` | 23 / 3 | `ov8858_s_stream on: 1, 1632x1224@30` |
| 拔掉后 | 18:21:49 | 34 → 0 | PID 1101 仍存活 | 23 / 3 | MIPI error packet 刷屏 |
| 插回后 | 18:23:05 | 仍 0 | PID 1101 仍存活 | 23 / 3 | 无新的 `s_stream on:1` |

### 3.1 拔之前

```
PID 1101  Sl  12.9%  RSS 3732  ELAPSED 04:32
fd=23 threads=3
metrics: 150,150,150,150,0,0,0,1,...,29.87,29.87,29.87
```

![F4 拔之前](evidence/f4_before.png)

### 3.2 拔掉后

```
metrics: 366519,34,34,34,35,...,6.74,6.74,6.93
metrics: 371533,0,0,0,0,...,0.00,0.00,0.00
```

- `cap` 从 150 掉到 34，再掉到 0
- 进程 `Sl`，fd 23，线程 3 都没变
- dmesg：`rkisp-vir0: MIPI error: packet: ...` 刷屏

![F4 拔掉后](evidence/f4_unplug.png)

### 3.3 插回后

```
metrics: 441738,0,0,0,0,...,0.00,0.00,0.00
metrics: 446752,0,0,0,0,...,0.00,0.00,0.00
```

- 仍然 `cap=0`
- dmesg 没有新的 `ov8858_s_stream on:1`
- 插回本身没有触发 sensor 重新初始化

![F4 插回后](evidence/f4_replug.png)

---

## 4. 应用层行为

### 4.1 原始代码：静默假死

```c
ret = video_capture(CAMERA_A, &frame);

if (ret < 0) {
    break;
}

if (ret == 0) {
    continue;        /* poll 100ms 超时，继续等 */
}
```

`v4l2_capture()`：

```c
ret = poll(fds, 1, 100);
if (ret == 0)
    return 0;        /* 超时返回 0，不是 -1 */
```

拔掉后：

- `poll` 一直超时
- `video_capture` 一直返回 0
- 主循环一直 `continue`
- 进程不退出，也不恢复

### 4.2 修复后：3 秒检测 + 停流重建

新增状态机：

```
连续 3 秒无帧
  → STREAMOFF
  → 等 300ms
  → 重新 QBUF 所有 buffer
  → STREAMON
  → 等帧 2 秒
      → 有帧：恢复
      → 无帧：返回 -1，进程退出
```

实际日志：

```
capture: no frame for 3000 ms, recovering...
VIDIOC_STREAMON: Input/output error
capture: STREAMON failed
capture: recovery failed, fatal
capture fatal after recovery, exit for watchdog restart
```

- 应用确实检测到了
- 也确实尝试了停流/起流
- 但 `STREAMON` 返回 `EIO`
- 进程退出 `rc=2`
- 看门狗可以重启

### 4.3 为什么不在应用里 close/reopen

`REQBUFS` 会重新分配 V4L2 buffer，`EXPBUF` 会得到新的 dmabuf fd；  
而 MPP 已经 import 了旧 fd，应用内直接 close/reopen 会让编码器拿到失效 buffer。

所以：

- 能软恢复就 `STREAMOFF/ON`
- 软恢复失败就退出整个进程，让 MPP + V4L2 一起重建
- 仍失败则看门狗 reboot

---

## 5. 驱动/传感器层

### 5.1 关键日志

```
m00_b_ov8858 1-0036: start stream failed while write regs
rkisp-vir0: waiting on params stream off event timeout
rockchip-csi2-dphy1: No link between dphy and sensor
rkisp-vir0: update sensor info failed -19
```

| 日志 | 含义 |
|---|---|
| `start stream failed while write regs` | sensor 寄存器写失败，s_stream 起不来 |
| `waiting on params stream off event timeout` | ISP 停流超时，流水线状态不干净 |
| `No link between dphy and sensor` | CSI 链路没有 sensor |
| `update sensor info failed -19` | `ENODEV`，设备不可用 |

### 5.2 插回后为什么没有恢复

- 插回只恢复了物理连接
- 驱动没有重新 `probe`，也没有重新 `s_stream`
- 应用重启后虽然日志出现 `s_stream on:1`，但紧接着 `start stream failed while write regs`
- 说明 sensor/CSI 已经处于无法通过软件写寄存器恢复的状态

### 5.3 唯一恢复方式

```
reboot
```

重启后：

```
ov8858: Detected OV008858 sensor, REVISION 0xb2
ov8858_s_stream: on: 1, 1632x1224@30
cap=150
```

---

## 6. 分层定性

| 层 | 结论 | 依据 |
|---|---|---|
| 应用层 | **通过** | 3 秒检测、STREAMOFF/ON、退出 rc=2、看门狗 |
| V4L2/驱动层 | **失败** | `STREAMON` EIO、ov8858 写寄存器失败、rkisp 停流超时 |
| 传感器/CSI | **未恢复** | 插回不重新 s_stream，需断电/reboot |
| 最终恢复方式 | 断电/reboot | 重启后 cap=150 |

**不是应用逻辑 bug。**

---

## 7. 为什么可以判定“应用没问题”

1. **同一二进制拔之前正常**：2955 帧、29.87fps、无错误。
2. **应用错误处理完整**：检测、停流、重启流、退出，都有日志。
3. **错误来自内核 ioctl**：`STREAMON` 返回 `EIO`，不是应用伪造。
4. **失败点在下层**：ov8858 写寄存器、rkisp 停流、CSI link。
5. **应用无法绕过**：应用只能发 ioctl，不能直接复位 sensor/CSI。
6. **重启程序也无效**：说明不是应用状态，而是驱动/硬件状态。

---

## 8. 已做的代码修复

### 8.1 `src/video_capture/v4l2_mplane_dma.c`

- 新增 `timeout_count`
- 连续 3 秒 `poll` 超时/`POLLERR` → `v4l2_recover()`
- `STREAMOFF` → 300ms → 重新 QBUF → `STREAMON`
- 2 秒内无帧 → 返回 -1
- 不做 close/reopen，避免 dmabuf fd 变化

### 8.2 `src/app/main.c`

- 采集致命失败返回 `2`
- 编码失败返回 `3`
- 正常退出返回 `0`
- 之前 `return 0` 会让看门狗误判为正常退出

### 8.3 `scripts/rk_cam_watchdog.sh`

- 异常退出自动重启
- 连续失败 3 次可选 reboot
- `ALLOW_REBOOT=0` 只提示
- 跑满 30 秒再挂不计失败

---

## 9. 还没解决的部分

1. **驱动层热插拔复位**：`ov8858_s_stream` 写寄存器失败后没有 power-cycle/reset。
2. **CSI 链路恢复**：`rkisp_stream_stop timeout` 后没有重新初始化 pipeline。
3. **应用内 close/reopen**：会换 dmabuf fd，需要和 MPP 一起重建；当前选择退出进程。
4. **systemd 固化**：reboot 后看门狗不会自动起来，需要 service。

---

## 10. 附注：测试中的硬件事件

在后续某次拔插尝试中，摄像头模组出现：

- 发热明显
- 烧糊气味
- 模组内部有可晃动、会响的小圆球

随后冷启动日志出现：

```
ov8858: Unexpected sensor id(000000), ret(-5)
```

测试立即停止。

这说明：

- 该模组已物理损坏；
- CSI 排线不适合带电拔插；
- 后续测试必须断电插拔，或使用支持热插拔的接口。

此事件不改变前面的分层结论：

> **应用层通过；失败在驱动/传感器链路；不是应用逻辑 bug。**

---

## 11. 复盘

1. **静默假死比崩溃更危险**：进程活着、fd/线程正常，但 cap=0，监控不细看会以为在跑。
2. **应用层要能检测“无帧”**：不能只依赖 ioctl 返回 -1。
3. **软恢复要留退路**：STREAMOFF/ON 失败必须退出，不能让进程空转。
4. **退出码要正确**：`return 0` 会让看门狗失效。
5. **客户端不能作为服务端判据**：ffplay 会因时钟/显示问题假死，ffmpeg 的 `frame=` 更可靠。
6. **CSI 不是 USB**：不支持热插拔，测试规范必须写清楚。
