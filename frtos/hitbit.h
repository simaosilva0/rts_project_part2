#ifndef HITBIT_H
#define HITBIT_H

#include "FreeRTOS.h"
#include "task.h"

extern TaskHandle_t hitbit_task;        /* set by main(); adhb 1 resumes it */

BaseType_t hitbit_init(void);           /* call once in main(), before the scheduler */
void vHitBitTask(void *pvParameters);   /* Hit Bit game (Part 3) */

#endif
