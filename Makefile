# ==========================================================
#  RK3568 (aarch64) 递归构建 Makefile —— 采集 + 编码 + live555 推流
#
#    make                     交叉编译
#    make CROSS_COMPILE=      在板子上本地编译
#    make clean / distclean
# ==========================================================

CROSS_COMPILE ?= aarch64-rockchip-linux-gnu-

AS		= $(CROSS_COMPILE)as
LD		= $(CROSS_COMPILE)ld
CC		= $(CROSS_COMPILE)gcc
CXX		= $(CROSS_COMPILE)g++
CPP		= $(CC) -E
AR		= $(CROSS_COMPILE)a
NM		= $(CROSS_COMPILE)nm

STRIP		= $(CROSS_COMPILE)strip
OBJCOPY		= $(CROSS_COMPILE)objcopy
OBJDUMP		= $(CROSS_COMPILE)objdump

export AS LD CC CXX CPP AR NM
export STRIP OBJCOPY OBJDUMP

# 工具链自带的 libisl/libmpfr，cc1/cc1plus 依赖它们
TOOLCHAIN_LIB := $(dir $(CROSS_COMPILE))../lib
export LD_LIBRARY_PATH := $(TOOLCHAIN_LIB):$(LD_LIBRARY_PATH)

CFLAGS := -Wall -O2 -g
CFLAGS += -I $(shell pwd)/include
CFLAGS += -I $(shell pwd)/mpp_include
CFLAGS += -I $(shell pwd)/live555/liveMedia/include
CFLAGS += -I $(shell pwd)/live555/groupsock/include
CFLAGS += -I $(shell pwd)/live555/UsageEnvironment/include
CFLAGS += -I $(shell pwd)/live555/BasicUsageEnvironment/include
CFLAGS += -DNO_OPENSSL -DBSD=1

# MPP 与 live555 都是静态/动态本地库
LDFLAGS := -L$(shell pwd)/mpp_lib -lrockchip_mpp \
           -L$(shell pwd)/live555/liveMedia -lliveMedia \
           -L$(shell pwd)/live555/groupsock -lgroupsock \
           -L$(shell pwd)/live555/UsageEnvironment -lUsageEnvironment \
           -L$(shell pwd)/live555/BasicUsageEnvironment -lBasicUsageEnvironment \
           -lpthread -ldl -lm

export CFLAGS LDFLAGS

TOPDIR := $(shell pwd)
export TOPDIR

TARGET := rk_cam_rtsp

obj-y += src/

all : start_recursive_build $(TARGET)
	@echo $(TARGET) has been built!

start_recursive_build:
	make -C ./ -f $(TOPDIR)/Makefile.build

$(TARGET) : start_recursive_build
	$(CXX) -o $(TARGET) built-in.o $(LDFLAGS)

clean:
	rm -f $(shell find -name "*.o")
	rm -f $(TARGET)

distclean:
	rm -f $(shell find -name "*.o")
	rm -f $(shell find -name "*.d")
	rm -f $(TARGET)
