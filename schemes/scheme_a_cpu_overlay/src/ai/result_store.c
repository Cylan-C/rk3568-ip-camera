#include <string.h>
#include <time.h>

#include "result_store.h"

int64_t result_now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

int result_store_init(ResultStore *store)
{
    if (!store)
        return -1;
    memset(store, 0, sizeof(*store));
    pthread_mutex_init(&store->lock, NULL);
    return 0;
}

void result_store_deinit(ResultStore *store)
{
    if (!store)
        return;
    pthread_mutex_destroy(&store->lock);
}

void result_store_publish(ResultStore *store, const InferResult *result)
{
    if (!store || !result)
        return;

    pthread_mutex_lock(&store->lock);
    store->result = *result;
    store->has_result = 1;
    pthread_mutex_unlock(&store->lock);
}

int result_store_select(ResultStore *store, uint64_t current_frame_id,
                        int ttl_ms, InferResult *out)
{
    int64_t now;
    int ok = 0;

    if (!store || !out)
        return 0;

    now = result_now_us();
    pthread_mutex_lock(&store->lock);
    if (store->has_result &&
        store->result.src_frame_id <= current_frame_id &&
        now - store->result.done_us <= (int64_t)ttl_ms * 1000 &&
        now >= store->result.done_us) {
        *out = store->result;
        ok = 1;
    }
    pthread_mutex_unlock(&store->lock);
    return ok;
}
