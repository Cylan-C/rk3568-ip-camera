#ifndef _ENCODER_MANAGER_H
#define _ENCODER_MANAGER_H

#include <stdint.h>
#include <stddef.h>

#include "frame.h"

#define ENCODER_COUNT 1

enum encoder_index {
    ENCODER_A,
};

/* 编码器每产出一段码流调用一次；data 是 Annex-B（可含多个 NAL） */
typedef void (*encoder_packet_cb)(void *ctx, const uint8_t *data, size_t len, int64_t pts);

typedef struct EncoderConfig
{
    int width;
    int height;
    int fps;
    int bitrate;        /* bps */
    int gop;
    const char *out_path;        /* 写文件时用；有回调时可为 NULL */
    encoder_packet_cb on_packet; /* 码流回调；NULL 表示写文件 */
    void *user;                  /* 回调上下文 */
} EncoderConfig;

typedef struct EncoderDevice
{
    const char *name;
    void *p_priv;
    int  (*init)(struct EncoderDevice *self, const EncoderConfig *cfg);
    int  (*encode)(struct EncoderDevice *self, const VideoFrame *frame);
    int  (*flush)(struct EncoderDevice *self);
    void (*close)(struct EncoderDevice *self);
    struct EncoderDevice *next;
} EncoderDevice, *PEncoderDevice;

int  encoder_system_init(const EncoderConfig *cfg);
int  encoder_encode(enum encoder_index index, const VideoFrame *frame);
int  encoder_flush(enum encoder_index index);
void encoder_system_end(void);

#endif // !_ENCODER_MANAGER_H
