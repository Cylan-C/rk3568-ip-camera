#include <stdio.h>
#include <string.h>

#include "encoder_manager.h"

static PEncoderDevice g_p_encoders = NULL;
static PEncoderDevice g_p_enc[ENCODER_COUNT] = { NULL };
static int g_enc_inited[ENCODER_COUNT] = { 0 };

/* 尾插注册；重复注册直接返回，避免成环 */
void encoder_register(PEncoderDevice p_dev)
{
    PEncoderDevice p_tmp;

    if (!p_dev)
        return;

    for (p_tmp = g_p_encoders; p_tmp; p_tmp = p_tmp->next)
        if (p_tmp == p_dev)
            return;

    p_dev->next = g_p_encoders;
    g_p_encoders = p_dev;
}

PEncoderDevice encoder_select(const char *name)
{
    PEncoderDevice p_tmp = g_p_encoders;

    if (!name)
        return NULL;

    while (p_tmp)
    {
        if (p_tmp->name && !strcmp(name, p_tmp->name))
            return p_tmp;
        p_tmp = p_tmp->next;
    }
    return NULL;
}

static int encoder_index_ok(enum encoder_index index)
{
    if (index < 0 || index >= ENCODER_COUNT)
    {
        fprintf(stderr, "invalid encoder index: %d\n", (int)index);
        return 0;
    }
    if (!g_p_enc[index])
    {
        fprintf(stderr, "encoder %d not initialized\n", (int)index);
        return 0;
    }
    return 1;
}

int encoder_system_init(const EncoderConfig *cfg)
{
    PEncoderDevice p_dev;
    extern EncoderDevice mpp_encoder_dev;

    if (!cfg || (!cfg->out_path && !cfg->on_packet) || cfg->width <= 0 || cfg->height <= 0)
    {
        fprintf(stderr, "invalid encoder config\n");
        return -1;
    }

    encoder_register(&mpp_encoder_dev);

    p_dev = encoder_select("mpp_h264");
    if (!p_dev)
    {
        fprintf(stderr, "encoder \"mpp_h264\" not found\n");
        return -1;
    }
    g_p_enc[ENCODER_A] = p_dev;

    if (p_dev->init(p_dev, cfg) < 0)
    {
        fprintf(stderr, "encoder init failed\n");
        g_p_enc[ENCODER_A] = NULL;
        return -1;
    }

    g_enc_inited[ENCODER_A] = 1;
    return 0;
}

int encoder_set_osd(enum encoder_index index, const EncoderOsdConfig *osd)
{
    if (!encoder_index_ok(index) || !osd)
        return -1;
    if (!g_p_enc[index]->set_osd)
        return -1;
    return g_p_enc[index]->set_osd(g_p_enc[index], osd) < 0 ? -1 : 0;
}

int encoder_encode(enum encoder_index index, const VideoFrame *frame)
{
    if (!encoder_index_ok(index) || !frame)
        return -1;
    return g_p_enc[index]->encode(g_p_enc[index], frame) < 0 ? -1 : 0;
}

int encoder_flush(enum encoder_index index)
{
    if (!encoder_index_ok(index))
        return -1;
    return g_p_enc[index]->flush(g_p_enc[index]) < 0 ? -1 : 0;
}

void encoder_system_end(void)
{
    int i;

    for (i = 0; i < ENCODER_COUNT; i++)
    {
        if (g_p_enc[i] && g_enc_inited[i])
        {
            g_p_enc[i]->flush(g_p_enc[i]);
            g_p_enc[i]->close(g_p_enc[i]);
            g_enc_inited[i] = 0;
        }
        g_p_enc[i] = NULL;
    }
}
