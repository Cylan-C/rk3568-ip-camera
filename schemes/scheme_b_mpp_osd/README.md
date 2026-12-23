# Scheme B: V4L2 → MPP + MPP OSD

## 路径

```text
V4L2 NV12
  → MPP 直接 import（编码路径零拷贝）
  → MPP 编码器内部 OSD
  → H.264
```

检测路径：

```text
V4L2 dmabuf → RGA letterbox → RKNN → 最新结果
→ OSD
```

方案 B 的编码路径不需要 RGA 把源帧拷贝到 `enc_buf`；overlay 由 MPP 编码器内部 OSD 完成。

## 编译

```bash
cd schemes/scheme_b_mpp_osd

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
cd schemes/scheme_b_mpp_osd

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
