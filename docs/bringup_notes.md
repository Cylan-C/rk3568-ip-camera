# 调试记录

这里记录 v1/v2 调试过程中比较有代表性的几个问题。它们不是独立的功能模块，而是本项目定位到系统层、驱动层或用户态 ABI 的过程。

## 1. C 语言 manager + 虚表分层

v1 就把采集、编码、推流拆成了三层，v2 延续了这个结构：

```text
app/main.c
  → video_capture_manager / encoder_manager / stream_manager
  → 具体的 vtable 实现
  → V4L2 / MPP / live555
```

`VideoDevice` 结构里放函数指针，相当于 C 版本的虚表；`p_priv` 放具体设备私有数据；`self` 相当于 `this`。

```c
typedef struct VideoDevice
{
    char *name;
    void *p_priv;
    int  (*init)(struct VideoDevice *self,
                 const char *dev_name, int w, int h, uint32_t pixfmt);
    int  (*start)(struct VideoDevice *self);
    int  (*capture)(struct VideoDevice *self);
    void (*stop)(struct VideoDevice *self);
    void (*close)(struct VideoDevice *self);
} VideoDevice;
```

这套结构让 manager 层不需要知道 V4L2 的具体 ioctl。v2 的 `InferDevice`、`OverlayManager` 也复用了类似思路。

## 2. V4L2/MIPI 日志刷屏与 MaskROM 恢复

在一次摄像头相关调试后，串口开始无限刷 MIPI error，输入无响应，重启后也进不了登录界面。

恢复过程中确认：

```text
1. PC 端 RKDevTool 一开始认不到设备
2. 安装 DriverAssitant_v5.12，按住 RECOVERY 上电，进入 MASKROM
3. 换 USB 口/线后，工具下载 loader，能读分区表
4. 分区表：uboot / boot / rootfs
5. 只刷 boot 分区的一个临时 boot 镜像，系统恢复登录
6. 后续再恢复摄像头、查设备树
```

这次恢复没有重刷 rootfs，也没有重刷 U-Boot。它说明：

```text
MaskROM 是 SoC 内部兜底通道，进入 MaskROM 不等于 U-Boot 已损坏；
只刷 boot 能恢复，说明问题更可能位于 boot 携带的 kernel/DTB/摄像头初始化阶段，
而不是 rootfs 或 U-Boot。
```

## 3. OV8858 设备树

摄像头已经能在格式枚举中看到 NV12，但 `STREAMON` 报：

```text
rockchip-csi2-dphy1: No link between dphy and sensor
rkisp-vir0: update sensor info failed -19
```

后续定位到设备树：

```text
generic DTS 只包含 rk3566.dtsi，不包含 rk3568-lubancat-csi2.dtsi
板级 DTS 才 include csi2 定义，并提供 cam_dovdd/cam_avdd/cam_dvdd
csi2.dtsi 中 sensor 默认 status = "disabled"
```

修改板级 DTS：

```dts
&ov8858 {
    status = "okay";
    pwdn-gpios  = <&gpio0 RK_PC0 GPIO_ACTIVE_HIGH>;
    reset-gpios = <&gpio0 RK_PC1 GPIO_ACTIVE_HIGH>;
};
```

并选择板级 `RK_KERNEL_DTS`、重新编译、重建 extboot。验证日志：

```text
ov8858 1-0036: Detected OV008858 sensor, REVISION 0xb2
rockchip-csi2-dphy csi2-dphy1: dphy1 matches m00_b_ov8858 1-0036:bus type 4
rkisp-vir0: Async subdev notifier completed
```

后续比较方便的做法是只更新 boot 分区中的 dtb：

```text
boot = /dev/mmcblk0p2（ext2）
rootfs = /dev/mmcblk0p3
rk-kernel.dtb 是指向 dtb/rk3568-lubancat-2n-v3.dtb 的符号链接
```

注意符号链接陷阱：备份/替换时要先 `readlink -f` 找到真实文件，并校验 MD5。

## 4. 内存泄漏

v1 长稳测试发现 RSS 持续增长：

```text
修复前 55 分钟：RSS +33.42 MB，PSS +33.42 MB，约 353 B/帧
修复后 55 分钟：RSS +0.46 MB，PSS +0.31 MB
```

根因：

```text
mpp_encode() 每帧 mpp_frame_init()，没有配对 mpp_frame_deinit()
```

修复后泄漏基本消失。这个排查过程也是后续做 `metrics` 和 `resource_monitor` 的动机之一：不能只看程序是否还在运行，还要看内存、fd 和线程数是否长期稳定。

## 5. live555 NAL 队列与缓冲区

早期 RTSP 发送侧使用较小的 NAL 队列，码流较大时容易出现队列压力。v2 方案中保留/调整了：

```text
Annex-B NAL chunk 拆分
有界 NalQueue
队列满时丢旧帧
等 IDR / SPS/PPS 策略
RTSP TCP 拉流
```

这部分的工程目标是：

```text
采集/编码侧不能因为客户端慢而无限阻塞；
客户端恢复后能重新从关键帧继续；
不能无限堆积 NAL 造成内存增长。
```

## 6. RGA / glibc ABI

调试 RGA 时遇到：

```text
undefined reference to `log@GLIBC_2.29'
```

板子是 Debian 10，glibc 2.28；尝试使用的 RGA 1.9 预编译库要求 glibc 2.29。改用 RKNN Toolkit2 自带的 **RGA 1.10.1**（最高依赖 GLIBC_2.17）后，`imfill` 和真实 letterbox 测试通过。

结论：

```text
编译通过 ≠ 目标板能运行；
需要同时检查 CPU 架构、glibc/ABI、动态库符号版本和头文件版本。
```

## 7. RKNN 模型/运行时版本

`accuracy_dump` 曾出现：

```text
Invalid RKNN model version 6
```

模型文件本身没有坏，问题是 `accuracy_dump` 没有 rpath，root shell 又没有设置 `LD_LIBRARY_PATH`，导致加载了系统里的旧 `librknnrt.so`。解决方式是：

```text
为 accuracy_dump 增加 rpath，指向 scheme_b 中的 librknnrt.so/librga.so；
或者运行时显式设置 LD_LIBRARY_PATH。
```

模型与 runtime 版本不一致时，先检查实际加载的是哪一个 `librknnrt.so`：

```bash
ldd ./accuracy_dump | grep rknn
```

## 8. 采集坐标和预测坐标

`accuracy_dump` 最初保存的预测框是 640×640 模型输入坐标，而不是 1280×720 源图坐标。评估时表现为 IoU 匹配几乎全部失败。修复方式：

```text
保存 preds 前，用 letterbox 的 scale/pad 映射回源图坐标
```

这样标注、预测和 overlay 才能使用同一套源图坐标系。
