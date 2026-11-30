# 交叉编译与部署

## 1. 依赖

| 依赖 | 说明 |
|---|---|
| RK3568 BSP | Linux 4.19，`rkisp`、`ov8858` 驱动 |
| 交叉工具链 | `aarch64-rockchip-linux-gnu-`（SDK prebuilts） |
| Rockchip MPP | `librockchip_mpp.so*`，从 SDK 获取 |
| live555 | 仓库自带源码，需交叉编译 |

## 2. 放入 MPP 库

```bash
cp <SDK>/debian/binary/usr/lib/aarch64-linux-gnu/librockchip_mpp.so* mpp_lib/
ls -l mpp_lib/
```

仓库不提交 `.so`，原因见 `NOTICE.md`。

## 3. 交叉编译 live555

先把工具链加入 PATH：

```bash
export PATH=<toolchain>/bin:$PATH
which aarch64-rockchip-linux-gnu-gcc
```

然后：

```bash
cd live555
./genMakefiles linux
make -j4 \
  CROSS_COMPILE=aarch64-rockchip-linux-gnu- \
  CC=aarch64-rockchip-linux-gnu-gcc \
  CXX=aarch64-rockchip-linux-gnu-g++ \
  AR=aarch64-rockchip-linux-gnu-ar
```

### 常见坑

| 现象 | 解决 |
|---|---|
| `CPP` 被改成 `gcc -E`，`.cpp.o` 规则失效 | 恢复 `CPP = cpp` |
| `-std=c++20` 不认识 | 改 `-std=c++2a`（gcc 9.3） |
| `libisl.so.15: not found` | `export LD_LIBRARY_PATH=<toolchain>/lib` |
| 缺 `openssl/ssl.h` | 编译加 `-DNO_OPENSSL` |
| `UINT_MAX` 未声明 | 加 `-include climits` |
| `atomic_flag` 没有 `test()` | 用 `test_and_set` + `clear` 模拟 |
| `deliverFrame()` 不存在 | 改用 `afterGetting(this)` |

## 4. 编译项目

```bash
export CROSS_COMPILE=aarch64-rockchip-linux-gnu-
make -j4
file rk_cam_rtsp
```

期望：

```
ELF 64-bit LSB executable, ARM aarch64, dynamically linked
```

清理：

```bash
make clean
```

## 5. 部署

NFS 方式：

```bash
# 板子
mount -t nfs <vm-ip>:/path/to/nfs_rootfs /mnt/nfs
cd /path/to/rk3568-ip-camera
```

或者 `scp`：

```bash
scp rk_cam_rtsp root@<board-ip>:/tmp/
```

## 6. 运行

```bash
cd /path/to/rk3568-ip-camera

export RK_METRICS_FILE=$PWD/data/metrics.csv
mkdir -p data

nohup ./rk_cam_rtsp > /tmp/demo.log 2>&1 &
echo $! > /tmp/demo.pid

sleep 2
tail -n 20 /tmp/demo.log
```

期望：

```
config: loaded config/rk_cam_rtsp.conf (1280x720@30, ...)
stream: rtsp://<board-ip>:8554/live
http: metrics on 0.0.0.0:8080/metrics
start: capture -> encode -> ...
```

## 7. 停止

```bash
kill -INT $(cat /tmp/demo.pid)
```

程序会：

```
exit loop
encoder_system_end
video_capture_end
stream_system_end
metrics_close
```

## 8. 看门狗

```bash
./scripts/rk_cam_watchdog.sh
```

异常退出自动重启；连续 3 次失败可 `reboot`：

```bash
ALLOW_REBOOT=1 REBOOT_AFTER=3 ./scripts/rk_cam_watchdog.sh
```

注意：看门狗自己会启动 `rk_cam_rtsp`，不要再手动起一个。

## 9. 配置文件路径

默认：

```
./config/rk_cam_rtsp.conf
```

从其他目录启动时：

```bash
export RK_CAM_CONFIG=/path/to/rk3568-ip-camera/config/rk_cam_rtsp.conf
```

## 10. 串口/网络

- 串口：`/dev/ttyUSB0`，115200
- 板子 RNDIS IP：`192.168.137.2`
- 虚拟机侧：`192.168.137.1`

确认：

```bash
ip -brief addr
ss -lntp | grep -E "8554|8080"
```
