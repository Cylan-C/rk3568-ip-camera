# 11_accuracy_test / accuracy_dump
# 复用 10 项目的 V4L2 / RGA / RKNN 模块，只生成准确率测试帧和检测结果。

CROSS_COMPILE ?= /home/lubancat/SDKs/rk3568_sdk/prebuilts/gcc/linux-x86/aarch64/gcc-buildroot-9.3.0-2020.03-x86_64_aarch64-rockchip-linux-gnu/bin/aarch64-rockchip-linux-gnu-
CC := $(CROSS_COMPILE)gcc
CXX := $(CROSS_COMPILE)g++

# 工具链自带的 libisl/libmpfr，cc1/cc1plus 依赖它们
TOOLCHAIN_LIB := $(dir $(CROSS_COMPILE))../lib
export LD_LIBRARY_PATH := $(TOOLCHAIN_LIB):$(LD_LIBRARY_PATH)

APP10 ?= ../../../schemes/scheme_b_mpp_osd
CFLAGS := -Wall -O2 -g \
          -I$(APP10)/include \
          -I$(APP10)/third_party/rga/1.10.1/include \
          -I$(APP10)/third_party/rknn/include
LDFLAGS := -L$(APP10)/third_party/rga/1.10.1/lib -lrga \
           -L$(APP10)/third_party/rknn/lib -lrknnrt \
           -Wl,-rpath,'$$ORIGIN/../../../schemes/scheme_b_mpp_osd' \
           -lpthread -ldl -lm

OBJS := $(APP10)/src/video_capture/built-in.o \
        $(APP10)/src/image_proc/built-in.o \
        $(APP10)/src/infer/built-in.o \
        $(APP10)/src/common/built-in.o

TARGET := accuracy_dump

all: $(TARGET)

$(TARGET): accuracy_dump.c $(OBJS)
	$(CC) $(CFLAGS) -c -o accuracy_dump.o accuracy_dump.c
	$(CXX) -o $@ accuracy_dump.o $(OBJS) $(LDFLAGS)

clean:
	rm -f $(TARGET) accuracy_dump.o

.PHONY: all clean
