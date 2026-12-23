# Scheme A: RGA copy + CPU overlay

## 路径

```text
V4L2 NV12
  → RGA 读取源帧，拷贝到 enc_buf（MPP 输入）
  → CPU 在 enc_buf 上画检测框
  → MPP H.264
```

检测路径：

```text
V4L2 dmabuf → RGA letterbox → RKNN → 最新结果
```

方案 A 的编码路径有一次 RGA 源帧拷贝，但 overlay 由 CPU 完成，绘制更灵活。

## 编译

```bash
cd schemes/scheme_a_cpu_overlay

# live555 源码需要先用同一套交叉工具链编译
cd live555
./genMakefiles linux
make -j4
cd ..

make -j4
```

运行时依赖与工具链说明见根目录 [README](../../README.md)。

## 运行

```bash
cd schemes/scheme_a_cpu_overlay

export RK_CAM_CONFIG=$PWD/config/rk_cam_rtsp.conf
export RK_METRICS_FILE=$PWD/data/metrics.csv
mkdir -p data

./rk_cam_rtsp
```

RTSP：

```text
rtsp://<board-ip>:8554/live
```

AI 关闭时使用：

```bash
export RK_CAM_CONFIG=$PWD/config/ai_off.conf
```

## 对比

A/B 结构和性能对比见 [docs/ab_comparison.md](../../docs/ab_comparison.md)。
