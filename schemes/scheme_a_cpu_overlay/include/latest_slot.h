#ifndef _LATEST_SLOT_H
#define _LATEST_SLOT_H

#include <pthread.h>

#include "frame_ref.h"

typedef struct LatestSlot
{
    FrameRef *ref;
    int stop;
    pthread_mutex_t lock;
    pthread_cond_t cond;
} LatestSlot;

int latest_slot_init(LatestSlot *slot);
void latest_slot_deinit(LatestSlot *slot);

/* 转移一个引用给 slot；旧帧会被替换并释放。 */
int latest_slot_put(LatestSlot *slot, FrameRef *ref);

/* 阻塞等待最新帧；返回的引用由调用者释放；stop 后返回 NULL。 */
FrameRef *latest_slot_wait(LatestSlot *slot);

void latest_slot_stop(LatestSlot *slot);
int  latest_slot_pending(LatestSlot *slot);

#endif // _LATEST_SLOT_H
