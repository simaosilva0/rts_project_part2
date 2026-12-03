#include "buzzer.h"
#include "queue.h"
#include "task.h"
#include "mbed.h"
#include <stdlib.h>     /* abs */
#include "shared.h"     /* config_get: tala, cs */

#define BUZZER_QUEUE_LEN 4
#define REQ_MODE         0xFF   /* not an alarm: config sound turned on/off */

#define TONE_PERIOD_US   1000                        /* starting tone: 1 kHz */
#define TONE_DUTY        0.5f                        /* starting duty: 50% */
#define MAX_ALARM_TICKS  (60u * configTICK_RATE_HZ)  /* tala max is 60 s */

#define POT_POLL         pdMS_TO_TICKS(100)          /* config sound: read the pots 10x per second */
#define PERIOD_MIN_US    250                         /* pot1 at one end: 4 kHz */
#define PERIOD_MAX_US    5000                        /* pot1 at the other end: 200 Hz */
#define PERIOD_STEP_US   50                          /* ignore pot noise smaller than this */
#define DUTY_MIN         0.05f                       /* 0 and 1 would be silent */
#define DUTY_MAX         0.95f

static QueueHandle_t buzzer_queue;      /* uint8_t: an alarm_src_t or REQ_MODE */
static PwmOut speaker(p26);
static AnalogIn pot1(p19), pot2(p20);

/* Only the buzzer task touches these, so they need no mutex. */
static bool  cs_on     = false;         /* config sound active */
static int   period_us = TONE_PERIOD_US;
static float duty      = TONE_DUTY;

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

/* adcs changed cs: copy it from the config. */
static void update_mode(void)
{
    config_t c;

    config_get(&c);
    cs_on = c.cs;
}

/* Config sound: pot1 sets the period, pot2 the duty cycle. */
static void read_pots(bool sounding)
{
    int p = PERIOD_MIN_US + (int)(pot1.read() * (PERIOD_MAX_US - PERIOD_MIN_US));

    duty = DUTY_MIN + pot2.read() * (DUTY_MAX - DUTY_MIN);
    if (abs(p - period_us) >= PERIOD_STEP_US) {     /* only real turns of the pot */
        period_us = p;
        speaker.period_us(period_us);   /* shared by every PWM pin, RGB LED included */
    }
    speaker.write(sounding ? duty : 0.0f);
}

/* Sound for `seconds`. Alarm requests that arrive meanwhile are dropped:
   the alarm already sounding covers them. In config sound, the pots are
   read while sounding, so turning them changes the tone live. */
static void sound_alarm(uint8_t seconds)
{
    TickType_t end = xTaskGetTickCount() + seconds * configTICK_RATE_HZ;
    TickType_t left;
    uint8_t req;

    speaker.write(duty);
    while ((left = ticks_left(end)) > 0) {
        if (cs_on && left > POT_POLL) {
            left = POT_POLL;                        /* wake up in time to read the pots */
        }
        if (xQueueReceive(buzzer_queue, &req, left) == pdPASS && req == REQ_MODE) {
            update_mode();                          /* adcs while sounding */
        }
        if (cs_on) {
            read_pots(true);
        }
    }
    speaker.write(0.0f);
}

/*-------------------------------------------------------------------------+
| Task: buzzer - sounds the alarms for tala seconds and, in config sound,
| lets the pots set the tone (Part 2: Isam Abbasi)
+--------------------------------------------------------------------------*/
void vBuzzerTask(void *pvParameters)
{
    uint8_t req;
    config_t c;

    speaker.period_us(period_us);
    speaker.write(0.0f);                            /* silent until an alarm */

    for (;;) {
        if (xQueueReceive(buzzer_queue, &req, cs_on ? POT_POLL : portMAX_DELAY) != pdPASS) {
            read_pots(false);                       /* timeout: only happens in config sound */
            continue;
        }
        if (req == REQ_MODE) {
            update_mode();
            continue;
        }
        config_get(&c);                             /* read tala now: mta may have changed it */
        if (c.tala > 0) {
            sound_alarm(c.tala);
        }
    }
}