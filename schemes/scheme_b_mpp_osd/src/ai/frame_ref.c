#include <stdlib.h>
#include <string.h>

#include "frame_ref.h"

FrameRef *frame_ref_create(const VideoFrame *frame,
                           frame_release_fn release, void *release_ctx)
{
    FrameRef *ref;

    if (!frame)
        return NULL;
    ref = (FrameRef *)calloc(1, sizeof(*ref));
    if (!ref)
        return NULL;

    ref->frame = *frame;
    ref->frame_id = frame->frame_id;
    ref->pts_us = frame->pts_us;
    atomic_init(&ref->refs, 1);
    ref->release = release;
    ref->release_ctx = release_ctx;
    return ref;
}

void frame_ref_get(FrameRef *ref)
{
    if (ref)
        atomic_fetch_add_explicit(&ref->refs, 1, memory_order_relaxed);
}

void frame_ref_put(FrameRef *ref)
{
    if (!ref)
        return;
    if (atomic_fetch_sub_explicit(&ref->refs, 1, memory_order_acq_rel) == 1) {
        if (ref->release)
            ref->release(ref->release_ctx, &ref->frame);
        free(ref);
    }
}

const VideoFrame *frame_ref_frame(const FrameRef *ref)
{
    return ref ? &ref->frame : NULL;
}
