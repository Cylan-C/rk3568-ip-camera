# 排障笔记

记录项目里真实遇到并解决的问题，按“现象 → 定位 → 根因 → 修复”整理。

## 1. 画面流畅但延迟 16 秒

**现象**：RTSP 画面流畅，但内容是 10~20 秒前；启动后等得越久再连，延迟越大。

**定位**：

- 启动后 1 秒连 vs 等 15 秒连，延迟不同
- 打印队列深度，连上后一直是 200 多

**根因**：客户端连上之前，队列已把 240 个 NAL 存满（约 16 秒）；生产 15fps、消费 15fps，积压永远不排空。

**修复**：

- 客户端连接时 `queue.clear()`
- 无消费者时只缓存 SPS/PPS、不入队
- 队列 240 → 10

## 2. 花屏，ffplay 报 Invalid level prefix

**现象**：跑约 30 秒后板子打印 `input frame data was too large`；ffplay 报 `Invalid level prefix`、`corrupted macroblock`。

**根因**：live555 `OutPacketBuffer::maxSize` 默认 60000，大 IDR 被截断。

**修复**：

```cpp
OutPacketBuffer::maxSize = 1000000;
```

必须在创建 RTPSink 之前设置。

## 3. 客户端连上瞬间花屏/黑屏

**根因**：队列清空后，从流中间开始交付，第一帧可能是 P 帧。

**修复**：`NalSource::fNeedKeyFrame`，新客户端丢弃 P，SPS/PPS 放行，等到 IDR。

## 4. MIPI error 刷屏，板子像死机

**现象**：串口无限刷 `MIPI error: size`，输入无响应。

**根因**：`capture_v20.c` 的 size 分支没有 `err_cnt++`，驱动末尾 `err_cnt > 50` 的屏蔽逻辑永远到不了。

**修复**：

```c
if ((state & state_err) &&
    dev->csi_dev.err_cnt++ < RKISP_CONTI_ERR_MAX)
    v4l2_warn(..., "MIPI error: size: 0x%08x\n", state);
```

最多 50 条，串口不再被刷死。

## 5. ISP 进入错误状态，poll 一直是 0

**现象**：采集一帧都拿不到，独立 probe 也 frames=0；STREAMOFF/ON 无效。

**根因**：CSI 错误状态置位后驱动只屏蔽中断、不恢复。

**处理**：断电重启；长期方案是驱动层复位。

## 6. 编码颜色错乱、横条

**现象**：H.264 解码后大面积绿紫、横向条纹，但码流合法。

**根因**：`ver_stride` 用了 16 对齐的 608，实际数据按 600 行存放；UV 偏移错 6400 字节。

**修复**：

```c
dev->ver_stride = fmt.fmt.pix_mp.height;
frame->size = width * height * 3 / 2;
```

## 7. 采集到了但一帧都不存

**根因**：`save_frames` 在 `v4l2_dev_open` 之前设置，open 内部 `memset` 把它清零。

**修复**：移到 open 成功之后。

## 8. RSS 55 分钟从 4MB 涨到 37MB

**根因**：`mpp_encode()` 每帧 `mpp_frame_init()`，但从未 `mpp_frame_deinit()`；EOS 帧同样。

**修复**：

```c
ret = p->mpi->encode_put_frame(p->ctx, mframe);
mpp_frame_deinit(&mframe);

if (ret != MPP_OK) ...
```

EOS：

```c
p->mpi->encode_put_frame(p->ctx, eos);
mpp_frame_deinit(&eos);
```

结果：55 分钟 RSS 仅 +0.46 MB。

## 9. ffmpeg 报 non monotonically increasing dts

**现象**：`Application provided invalid, non monotonically increasing dts...`

**原因**：同一帧的 SPS/PPS/IDR 多个 NAL 落在同一个 90kHz RTP 时间戳；或编码器回调 PTS 写死 0。

**影响**：

- 实时预览无影响
- 录制 MP4 可能有问题

**处理**：

- 测试：`-fflags +genpts`
- 长期：编码器传真实 PTS，live555 按帧设置 `fPresentationTime`

## 10. 摄像头拔插后采集假死

**现象**：拔掉摄像头后进程不退出，`cap=0`；插回不恢复。

**根因**：

- `poll` 超时返回 0，主循环一直 `continue`
- 没有 STREAMOFF/ON 或 close/reopen

**修复**：

- 3 秒无帧检测 → STREAMOFF/ON → 2 秒无帧返回 -1
- `main` 返回 rc=2
- 看门狗重启
- 连续 3 次失败可 reboot

**结论**：应用层通过，驱动/传感器链路失败；热插拔需要驱动复位或断电。

## 11. 热插拔导致模组损坏

**现象**：模组发热、烧糊味、内部异响；冷启动 `ov8858: Unexpected sensor id(000000)`。

**结论**：CSI 不支持带电拔插，测试必须断电操作。

## 12. 常用命令

```bash
# 内核日志
dmesg | grep -i -E "ov8858|rkisp|csi2-dphy|mipi" | tail -40

# 进程/线程
pidof rk_cam_rtsp
ps -T -p $(pidof rk_cam_rtsp)
top -H -p $(pidof rk_cam_rtsp)

# 内存
grep -E "VmRSS|VmHWM|Threads" /proc/$(pidof rk_cam_rtsp)/status
grep -E "^Rss|^Pss" /proc/$(pidof rk_cam_rtsp)/smaps_rollup

# 端口
ss -lntp | grep -E "8554|8080"

# 指标
curl http://192.168.137.2:8080/metrics

# RTSP
ffprobe -v error -show_entries stream=codec_name,width,height \
        -of default=nw=1 rtsp://192.168.137.2:8554/live
```
