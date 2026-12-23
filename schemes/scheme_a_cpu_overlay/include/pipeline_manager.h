#ifndef _PIPELINE_MANAGER_H
#define _PIPELINE_MANAGER_H

#include "config.h"

int pipeline_system_init(const AppConfig *cfg);
int pipeline_start(void);
void pipeline_stop(void);

#endif // _PIPELINE_MANAGER_H
