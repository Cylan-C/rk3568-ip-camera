#include <stdlib.h>
#include <string.h>

#include "frame_queue.h"

int frame_queue_init(FrameQueue *q, int capacity)
{
    if (!q || capacity < 1)
        return -1;

    memset(q, 0, sizeof(*q));
    q->items = (FrameRef **)calloc((size_t)capacity, sizeof(FrameRef *));
    if (!q->items)
        return -1;
    q->capacity = capacity;
    pthread_mutex_init(&q->lock, NULL);
    pthread_cond_init(&q->cond, NULL);
    return 0;
}

void frame_queue_deinit(FrameQueue *q)
{
    if (!q)
        return;

    pthread_mutex_lock(&q->lock);
    q->stop = 1;
    pthread_cond_broadcast(&q->cond);
    pthread_mutex_unlock(&q->lock);

    frame_queue_stop(q);

    for (int i = 0; i < q->count; ++i) {
        FrameRef *ref = q->items[(q->head + i) % q->capacity];
        frame_ref_put(ref);
    }
    q->count = 0;
    q->head = q->tail = 0;

    free(q->items);
    q->items = NULL;
    pthread_mutex_destroy(&q->lock);
    pthread_cond_destroy(&q->cond);
}

int frame_queue_push(FrameQueue *q, FrameRef *ref)
{
    FrameRef *dropped = NULL;

    if (!q || !ref)
        return -1;

    pthread_mutex_lock(&q->lock);
    if (q->stop) {
        pthread_mutex_unlock(&q->lock);
        frame_ref_put(ref);
        return -1;
    }

    if (q->count >= q->capacity) {
        dropped = q->items[q->head];
        q->head = (q->head + 1) % q->capacity;
        q->count--;
    }

    q->items[q->tail] = ref;
    q->tail = (q->tail + 1) % q->capacity;
    q->count++;
    pthread_cond_signal(&q->cond);
    pthread_mutex_unlock(&q->lock);

    if (dropped)
        frame_ref_put(dropped);
    return dropped ? 1 : 0;
}

FrameRef *frame_queue_pop(FrameQueue *q)
{
    FrameRef *ref;

    pthread_mutex_lock(&q->lock);
    while (q->count == 0 && !q->stop)
        pthread_cond_wait(&q->cond, &q->lock);

    if (q->stop && q->count == 0) {
        pthread_mutex_unlock(&q->lock);
        return NULL;
    }

    ref = q->items[q->head];
    q->head = (q->head + 1) % q->capacity;
    q->count--;
    pthread_mutex_unlock(&q->lock);
    return ref;
}

void frame_queue_stop(FrameQueue *q)
{
    if (!q)
        return;
    pthread_mutex_lock(&q->lock);
    q->stop = 1;
    pthread_cond_broadcast(&q->cond);
    pthread_mutex_unlock(&q->lock);
}

int frame_queue_count(FrameQueue *q)
{
    int n;

    if (!q)
        return 0;
    pthread_mutex_lock(&q->lock);
    n = q->count;
    pthread_mutex_unlock(&q->lock);
    return n;
}
