#ifndef _FRAME_REF_H
#define _FRAME_REF_H

#include <stdint.h>
#include <stdatomic.h>

#include "frame.h"

typedef void (*frame_release_fn)(void *ctx, const VideoFrame *frame);

typedef struct FrameRef
{
    VideoFrame frame;
    uint64_t  frame_id;
    int64_t   pts_us;
    atomic_int refs;

    frame_release_fn release;
    void *release_ctx;
} FrameRef;

FrameRef *frame_ref_create(const VideoFrame *frame,
                           frame_release_fn release, void *release_ctx);
void frame_ref_get(FrameRef *ref);
void frame_ref_put(FrameRef *ref);
const VideoFrame *frame_ref_frame(const FrameRef *ref);

#endif // _FRAME_REF_H
