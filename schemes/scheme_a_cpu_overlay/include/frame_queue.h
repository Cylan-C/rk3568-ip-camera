#ifndef _FRAME_QUEUE_H
#define _FRAME_QUEUE_H

#include <pthread.h>

#include "frame_ref.h"

typedef struct FrameQueue
{
    FrameRef **items;
    int capacity;
    int head;
    int tail;
    int count;
    int stop;

    pthread_mutex_t lock;
    pthread_cond_t cond;
} FrameQueue;

int frame_queue_init(FrameQueue *q, int capacity);
void frame_queue_deinit(FrameQueue *q);

/*
 * 转移一个引用给队列。
 * 返回 0=正常入队，1=队列满丢弃最旧帧后入队，-1=队列已停止。
 */
int frame_queue_push(FrameQueue *q, FrameRef *ref);

/* 阻塞取一帧；stop 后返回 NULL。调用者负责 frame_ref_put。 */
FrameRef *frame_queue_pop(FrameQueue *q);

void frame_queue_stop(FrameQueue *q);
int  frame_queue_count(FrameQueue *q);

#endif // _FRAME_QUEUE_H
