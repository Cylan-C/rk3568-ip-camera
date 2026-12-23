#include <stdio.h>
#include <string.h>

#include "infer_manager.h"

static InferDevice *g_infer_devs = NULL;

void infer_register(InferDevice *dev)
{
    InferDevice *p;

    if (!dev)
        return;
    for (p = g_infer_devs; p; p = p->next)
        if (p == dev)
            return;
    dev->next = g_infer_devs;
    g_infer_devs = dev;
}

InferDevice *infer_dev_select(const char *name)
{
    InferDevice *p = g_infer_devs;

    if (!name)
        return NULL;
    while (p) {
        if (p->name && !strcmp(p->name, name))
            return p;
        p = p->next;
    }
    return NULL;
}

int infer_system_init(void)
{
    extern InferDevice yolov8_infer_dev;
    infer_register(&yolov8_infer_dev);
    return 0;
}

InferDevice *infer_select(const char *name)
{
    return infer_dev_select(name);
}

void infer_system_deinit(void)
{
    g_infer_devs = NULL;
}
