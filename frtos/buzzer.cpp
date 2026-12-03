#include "buzzer.h"
#include "queue.h"
#include "task.h"


#define BUZZER_QUEUE_LEN 4
#define REQ_MODE         0xFF   /* not an alarm: config sound turned on/off */

#include "mbed.h"
#include "shared.h"     /* config_get: tala */

#define TONE_PERIOD_US   1000                        /* 1 kHz tone */
#define TONE_DUTY        0.5f                        /* 50% duty: loudest square wave */
#define MAX_ALARM_TICKS  (60u * configTICK_RATE_HZ)  /* tala max is 60 s */

static PwmOut speaker(p26);

static QueueHandle_t buzzer_queue;      /* uint8_t: an alarm_src_t or REQ_MODE */

BaseType_t buzzer_init(void)
{
    buzzer_queue = xQueueCreate(BUZZER_QUEUE_LEN, sizeof(uint8_t));
    return (buzzer_queue != NULL) ? pdPASS : pdFAIL;
}

static void send(uint8_t req)
{
    xQueueSend(buzzer_queue, &req, 0);      /* full: the task is already busy */
}

void buzzer_alarm(alarm_src_t src)
{
    send((uint8_t)src);
}

void buzzer_mode_changed(void)
{
    send(REQ_MODE);
}

/* Ticks left until `end`, 0 once it has passed. end is never more than
   60 s ahead, so a bigger result means the subtraction wrapped (it passed). */
static TickType_t ticks_left(TickType_t end)
{
    TickType_t left = end - xTaskGetTickCount();

    if (left > MAX_ALARM_TICKS) {
        return 0;
    }
    return left;
}

/* Sound for `seconds`. Requests that arrive meanwhile are taken out of the
   queue and dropped: the alarm already sounding covers them. */
static void sound_alarm(uint8_t seconds)
{
    TickType_t end = xTaskGetTickCount() + seconds * configTICK_RATE_HZ;
    TickType_t left;
    uint8_t req;

    speaker.write(TONE_DUTY);
    while ((left = ticks_left(end)) > 0) {
        xQueueReceive(buzzer_queue, &req, left);    /* sleeps until a request or the end */
    }
    speaker.write(0.0f);
}

/*-------------------------------------------------------------------------+
| Task: buzzer - sounds the alarms for tala seconds (Part 2: Isam Abbasi)
+--------------------------------------------------------------------------*/
void vBuzzerTask(void *pvParameters)
{
    uint8_t req;
    config_t c;

    speaker.period_us(TONE_PERIOD_US);
    speaker.write(0.0f);                            /* silent until an alarm */

    for (;;) {
        xQueueReceive(buzzer_queue, &req, portMAX_DELAY);
        if (req == REQ_MODE) {
            continue;                               /* config sound: step 3 */
        }
        config_get(&c);                             /* read tala now: mta may have changed it */
        if (c.tala > 0) {
            sound_alarm(c.tala);
        }
    }
}