# mpp_lib

本目录用于放置 Rockchip MPP 动态库，仓库不提交二进制。

从 SDK 复制：

```bash
cp <SDK>/debian/binary/usr/lib/aarch64-linux-gnu/librockchip_mpp.so* .
```

构建时 Makefile 会链接：

```make
-L$(PWD)/mpp_lib -lrockchip_mpp
```

运行时如果库不在系统路径：

```bash
export LD_LIBRARY_PATH=$PWD/mpp_lib:$LD_LIBRARY_PATH
```

版权与许可见项目根目录 `NOTICE.md`。
