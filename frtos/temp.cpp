#include "mbed.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "LM75B.h"
#include "shared.h"
#include "clock.h"
#include "i2c_bus.h"
#include "lcd.h"
#include "buzzer.h"
#include "temp.h"

#define REQ_READ    0
#define REQ_CONFIG  1
#define REPLY_WAIT  pdMS_TO_TICKS(1000)
#define MAX_PERIOD  (99u * 1000u)      /* pmon max, in ticks */

#define RGB_ACTIVE_LOW 1   /* common-anode LED on the Application Board: check on the board */

static LM75B  sensor(p28, p27);
static PwmOut led_r(p23), led_g(p24), led_b(p25);

static QueueHandle_t     req_q;      /* uint8_t requests, console -> task */
static QueueHandle_t     reply_q;    /* int16_t, task -> console */
static SemaphoreHandle_t rec_mutex;
static temp_records_t    rec;

BaseType_t temp_init(void)
{
    req_q     = xQueueCreate(4, sizeof(uint8_t));
    reply_q   = xQueueCreate(1, sizeof(int16_t));
    rec_mutex = xSemaphoreCreateMutex();
    if (!req_q || !reply_q || !rec_mutex)
        return pdFAIL;
    rec.valid = false;
    return pdPASS;
}

/*---- interface used by the console --------------------------------------*/

BaseType_t temp_read_now(int16_t *tenths)
{
    uint8_t r = REQ_READ;
    xQueueReset(reply_q);                       /* drop any stale reply */
    if (xQueueSend(req_q, &r, 0) != pdPASS)
        return pdFAIL;
    return xQueueReceive(reply_q, tenths, REPLY_WAIT);
}

void temp_config_changed(void)
{
    uint8_t r = REQ_CONFIG;
    xQueueSend(req_q, &r, 0);   /* if full, the task is already about to wake */
}

void temp_get_records(temp_records_t *r)
{
    xSemaphoreTake(rec_mutex, portMAX_DELAY);
    *r = rec;
    xSemaphoreGive(rec_mutex);
}

void temp_clear_records(void)
{
    xSemaphoreTake(rec_mutex, portMAX_DELAY);
    rec.valid = false;
    xSemaphoreGive(rec_mutex);
}

/*---- the five steps of a reading ----------------------------------------*/

static int16_t read_tenths(void)
{
    i2c_lock();
    float t = sensor.read();
    i2c_unlock();
    return (int16_t)(t * 10.0f + (t >= 0 ? 0.5f : -0.5f));   /* round to nearest */
}

static void set_rgb(int16_t t, const config_t &c)
{
    int lo = c.tlow * 10, hi = c.thigh * 10;   /* sat guarantees lo < hi */
    int r = 0, g = 0, b = 0;                   /* 0..1000 */

    if (t <= lo)       b = 1000;               /* pure blue */
    else if (t >= hi)  r = 1000;               /* pure red */
    else {
        int f = (t - lo) * 1000 / (hi - lo);   /* 0..1000 across the range */
        if (f < 500) { g = f * 2;         b = 1000 - g; }   /* blue -> green */
        else         { r = (f - 500) * 2; g = 1000 - r; }   /* green -> red  */
    }
#if RGB_ACTIVE_LOW
    led_r = 1.0f - r / 1000.0f;
    led_g = 1.0f - g / 1000.0f;
    led_b = 1.0f - b / 1000.0f;
#else
    led_r = r / 1000.0f;
    led_g = g / 1000.0f;
    led_b = b / 1000.0f;
#endif
}

static void update_records(int16_t t)
{
    struct tm now;
    clock_now(&now);                            /* outside the mutex */

    xSemaphoreTake(rec_mutex, portMAX_DELAY);
    if (!rec.valid) {
        rec.valid = true;
        rec.max = rec.min = t;
        rec.max_at = rec.min_at = now;
    } else {
        if (t > rec.max) { rec.max = t; rec.max_at = now; }
        if (t < rec.min) { rec.min = t; rec.min_at = now; }
    }
    xSemaphoreGive(rec_mutex);
}

static int16_t measure(void)
{
    config_t c;
    config_get(&c);

    int16_t t = read_tenths();
    lcd_show_temp(t);
    set_rgb(t, c);
    update_records(t);
    if (c.alat && (t < c.tlow * 10 || t > c.thigh * 10))
        buzzer_alarm(ALARM_TEMP);
    return t;
}

/*---- the task -------------------------------------------------------------*/

/* Ticks until `when`. next is never more than 99 s ahead, so a larger result
   means the subtraction wrapped because it already passed (same trick as Hit Bit). */
static TickType_t ticks_until(TickType_t when)
{
    TickType_t d = when - xTaskGetTickCount();
    return d > MAX_PERIOD ? 0 : d;
}

/* Start a new period from now; returns false when pmon = 0 (no periodic reads). */
static bool plan(TickType_t *next)
{
    config_t c;
    config_get(&c);
    if (c.pmon == 0)
        return false;
    *next = xTaskGetTickCount() + c.pmon * 1000;
    return true;
}

void vTempTask(void *pvParameters)
{
    TickType_t next = 0;
    bool periodic = plan(&next);

    if (periodic)
        measure();                              /* first value on the LCD at once */

    for (;;) {
        uint8_t req;
        TickType_t wait = periodic ? ticks_until(next) : portMAX_DELAY;

        if (xQueueReceive(req_q, &req, wait) == pdTRUE) {
            if (req == REQ_READ) {
                int16_t t = measure();
                xQueueSend(reply_q, &t, 0);     /* never blocks */
            } else {                            /* REQ_CONFIG: pmon changed */
                periodic = plan(&next);
            }
        } else {                                /* timeout: periodic read */
            measure();
            periodic = plan(&next);
        }
    }
}