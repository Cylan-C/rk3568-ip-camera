#ifndef _RESULT_STORE_H
#define _RESULT_STORE_H

#include <pthread.h>

#include "infer_manager.h"

typedef struct ResultStore
{
    InferResult result;
    int has_result;
    pthread_mutex_t lock;
} ResultStore;

int result_store_init(ResultStore *store);
void result_store_deinit(ResultStore *store);

void result_store_publish(ResultStore *store, const InferResult *result);

/*
 * 策略 A：
 *   取 src_frame_id <= current_frame_id 的最新结果；
 *   且 now_us - done_us <= ttl_ms。
 * 返回 1 表示可用。
 */
int result_store_select(ResultStore *store, uint64_t current_frame_id,
                        int ttl_ms, InferResult *out);

int64_t result_now_us(void);

#endif // _RESULT_STORE_H
