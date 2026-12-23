#ifndef _STREAM_MANAGER_H
#define _STREAM_MANAGER_H

#include <stdint.h>
#include <stddef.h>

#define STREAM_COUNT 1

enum stream_index {
    STREAM_A,
};

typedef struct StreamConfig
{
    int rtsp_port;            /* RTSP 端口，常用 8554 */
    const char *stream_name;  /* URL 路径，如 "live" */
    const char *description;  /* SDP 里的描述 */
    int fps;                  /* 帧率，用于 RTP 时间戳间隔 */
    int queue_max;            /* NAL 队列上限，0 表示默认 10 */
} StreamConfig;

/*
 * 推流设备接口。
 * push 接收 Annex-B 格式的 H.264 码流（可含多个 NAL、带起始码），
 * 内部负责拆分、缓存 SPS/PPS、入队、唤醒 live555。
 */
typedef struct StreamDevice
{
    const char *name;
    void *p_priv;
    int  (*init)(struct StreamDevice *self, const StreamConfig *cfg);
    int  (*start)(struct StreamDevice *self);
    int  (*push)(struct StreamDevice *self, const uint8_t *data, size_t len, int64_t pts);
    int  (*depth)(struct StreamDevice *self);   /* 当前队列深度，供 metrics 采样 */
    void (*stop)(struct StreamDevice *self);
    struct StreamDevice *next;
} StreamDevice, *PStreamDevice;

int  stream_system_init(const StreamConfig *cfg);
int  stream_start(enum stream_index index);
int  stream_push(enum stream_index index, const uint8_t *data, size_t len, int64_t pts);
int  stream_queue_depth(enum stream_index index);
void stream_system_end(void);

#endif // !_STREAM_MANAGER_H
