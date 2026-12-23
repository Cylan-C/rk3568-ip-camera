#include <stdlib.h>
#include <string.h>

#include "latest_slot.h"

int latest_slot_init(LatestSlot *slot)
{
    if (!slot)
        return -1;
    memset(slot, 0, sizeof(*slot));
    pthread_mutex_init(&slot->lock, NULL);
    pthread_cond_init(&slot->cond, NULL);
    return 0;
}

void latest_slot_deinit(LatestSlot *slot)
{
    if (!slot)
        return;
    latest_slot_stop(slot);
    if (slot->ref) {
        frame_ref_put(slot->ref);
        slot->ref = NULL;
    }
    pthread_mutex_destroy(&slot->lock);
    pthread_cond_destroy(&slot->cond);
}

int latest_slot_put(LatestSlot *slot, FrameRef *ref)
{
    FrameRef *old = NULL;

    if (!slot || !ref)
        return -1;

    pthread_mutex_lock(&slot->lock);
    if (slot->stop) {
        pthread_mutex_unlock(&slot->lock);
        frame_ref_put(ref);
        return -1;
    }
    old = slot->ref;
    slot->ref = ref;
    pthread_cond_signal(&slot->cond);
    pthread_mutex_unlock(&slot->lock);

    if (old)
        frame_ref_put(old);
    return old ? 1 : 0;
}

FrameRef *latest_slot_wait(LatestSlot *slot)
{
    FrameRef *ref;

    pthread_mutex_lock(&slot->lock);
    while (!slot->ref && !slot->stop)
        pthread_cond_wait(&slot->cond, &slot->lock);

    if (slot->stop && !slot->ref) {
        pthread_mutex_unlock(&slot->lock);
        return NULL;
    }

    ref = slot->ref;
    slot->ref = NULL;
    pthread_mutex_unlock(&slot->lock);
    return ref;
}

void latest_slot_stop(LatestSlot *slot)
{
    if (!slot)
        return;
    pthread_mutex_lock(&slot->lock);
    slot->stop = 1;
    pthread_cond_broadcast(&slot->cond);
    pthread_mutex_unlock(&slot->lock);
}

int latest_slot_pending(LatestSlot *slot)
{
    int pending;

    if (!slot)
        return 0;
    pthread_mutex_lock(&slot->lock);
    pending = (slot->ref != NULL);
    pthread_mutex_unlock(&slot->lock);
    return pending;
}
