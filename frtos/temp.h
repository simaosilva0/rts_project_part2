#ifndef TEMP_H
#define TEMP_H

#include "FreeRTOS.h"
#include <stdint.h>
#include <time.h>

typedef struct {
    bool      valid;          /* false until the first reading */
    int16_t   max, min;       /* tenths of a degree */
    struct tm max_at, min_at; /* RTC time of each record */
} temp_records_t;

BaseType_t temp_init(void);
void vTempTask(void *pvParameters);

/* for the console */
BaseType_t temp_read_now(int16_t *tenths);   /* rt: asks the task, waits for the reply */
void       temp_config_changed(void);        /* mmp: wake the task so it re-reads pmon */
void       temp_get_records(temp_records_t *r);
void       temp_clear_records(void);

#endif