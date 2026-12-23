#include <stdio.h>
#include <string.h>

#include "stream_manager.h"

static PStreamDevice g_p_streams = NULL;
static PStreamDevice g_p_stream[STREAM_COUNT] = { NULL };
static int g_stream_inited[STREAM_COUNT] = { 0 };

void stream_register(PStreamDevice p_dev)
{
    PStreamDevice p_tmp;

    if (!p_dev)
        return;

    for (p_tmp = g_p_streams; p_tmp; p_tmp = p_tmp->next)
        if (p_tmp == p_dev)
            return;

    p_dev->next = g_p_streams;
    g_p_streams = p_dev;
}

PStreamDevice stream_select(const char *name)
{
    PStreamDevice p_tmp = g_p_streams;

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

static int stream_index_ok(enum stream_index index)
{
    if (index < 0 || index >= STREAM_COUNT)
    {
        fprintf(stderr, "invalid stream index: %d\n", (int)index);
        return 0;
    }
    if (!g_p_stream[index])
    {
        fprintf(stderr, "stream %d not initialized\n", (int)index);
        return 0;
    }
    return 1;
}

int stream_system_init(const StreamConfig *cfg)
{
    PStreamDevice p_dev;
    extern StreamDevice live555_stream_dev;

    if (!cfg || !cfg->stream_name || cfg->rtsp_port <= 0 || cfg->rtsp_port > 65535)
    {
        fprintf(stderr, "invalid stream config\n");
        return -1;
    }

    stream_register(&live555_stream_dev);

    p_dev = stream_select("live555_rtsp");
    if (!p_dev)
    {
        fprintf(stderr, "stream \"live555_rtsp\" not found\n");
        return -1;
    }
    g_p_stream[STREAM_A] = p_dev;

    if (p_dev->init(p_dev, cfg) < 0)
    {
        fprintf(stderr, "stream init failed\n");
        g_p_stream[STREAM_A] = NULL;
        return -1;
    }

    g_stream_inited[STREAM_A] = 1;
    return 0;
}

int stream_start(enum stream_index index)
{
    if (!stream_index_ok(index))
        return -1;
    return g_p_stream[index]->start(g_p_stream[index]) < 0 ? -1 : 0;
}

int stream_push(enum stream_index index, const uint8_t *data, size_t len, int64_t pts)
{
    if (!stream_index_ok(index) || !data || len == 0)
        return -1;
    return g_p_stream[index]->push(g_p_stream[index], data, len, pts) < 0 ? -1 : 0;
}

int stream_queue_depth(enum stream_index index)
{
    if (!stream_index_ok(index))
        return -1;
    return g_p_stream[index]->depth(g_p_stream[index]);
}

void stream_system_end(void)
{
    int i;

    for (i = 0; i < STREAM_COUNT; i++)
    {
        if (g_p_stream[i] && g_stream_inited[i])
        {
            g_p_stream[i]->stop(g_p_stream[i]);
            g_stream_inited[i] = 0;
        }
        g_p_stream[i] = NULL;
    }
}
