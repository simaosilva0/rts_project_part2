#include "mbed.h"
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include "hitbit.h"
#include "shared.h"

#define HITBIT_PERIOD   200     /* ms between LED rotations */
#define HITBIT_DEBOUNCE 50      /* ms the button must be quiet before a press counts */
#define HITBIT_START    0b0101  /* first pattern of a game: LED1 and LED3 */
#define LED4_BIT        0b1000  /* bit of LED4 in the pattern (bit 0 = LED1) */

#define JOY_IRQ_PRIO    6       /* must be >= 5 to call FreeRTOS from the ISR */

#define WIN_BLINKS      3       /* times all 4 LEDs blink on a win */
#define WIN_BLINK_MS    200     /* ms on, then ms off, for each blink */

TaskHandle_t hitbit_task;

static BusOut leds(LED1, LED2, LED3, LED4);    /* bit 0 = LED1 ... bit 3 = LED4 */
static InterruptIn joy_centre(p14);            /* joystick centre: 1 while pressed */
static SemaphoreHandle_t press_sem;            /* given by the ISR on each press */
static TickType_t last_edge;                   /* tick of the button's last edge */

/*-------------------------------------------------------------------------+
| Joystick centre interrupts (rising edge = press, falling edge = release)
+--------------------------------------------------------------------------*/

/* Record this edge. True if the button was quiet for HITBIT_DEBOUNCE before it. */
static bool quiet_before_edge(void)
{
    TickType_t now = xTaskGetTickCountFromISR();
    bool quiet = (now - last_edge) >= HITBIT_DEBOUNCE;

    last_edge = now;
    return quiet;
}

static void press_isr(void)
{
    BaseType_t woken = pdFALSE;

    /* a bounce is never quiet before it */
    if (quiet_before_edge()) {
        xSemaphoreGiveFromISR(press_sem, &woken);
    }
    portYIELD_FROM_ISR(woken);
}

static void release_isr(void)
{
    quiet_before_edge();                /* only marks the edge: a release is not a press */
}

BaseType_t hitbit_init(void)
{
    press_sem = xSemaphoreCreateBinary();
    if (press_sem == NULL) {
        return pdFAIL;
    }

    NVIC_SetPriority(EINT3_IRQn, JOY_IRQ_PRIO);    /* every GPIO interrupt goes through EINT3 */
    joy_centre.rise(&press_isr);
    joy_centre.fall(&release_isr);
    return pdPASS;
}

/*-------------------------------------------------------------------------+
| Game steps
+--------------------------------------------------------------------------*/

/* Move every bit one LED toward LED4; the bit on LED4 wraps around to LED1. */
static uint8_t rotate(uint8_t pattern)
{
    bool wrap = (pattern & LED4_BIT) != 0;

    pattern = (pattern << 1) & 0b1111;
    if (wrap) {
        pattern |= 0b0001;
    }
    return pattern;
}

/* The button was pressed: a lit LED4 is a hit, a dark one a miss. */
static uint8_t hit_or_miss(uint8_t pattern)
{
    if (pattern & LED4_BIT) {
        return pattern & ~LED4_BIT;     /* hit: clear that bit */
    }

    return pattern | LED4_BIT;          /* miss: add a bit on LED4 */
}

/* Ticks left until the tick `when` (at most one period ahead), 0 if it has passed. */
static TickType_t ticks_until(TickType_t when)
{
    TickType_t left = when - xTaskGetTickCount();

    if (left > HITBIT_PERIOD) {         /* passed: the subtraction wrapped around */
        return 0;
    }
    return left;
}

/* Every bit was cleared: blink all 4 LEDs WIN_BLINKS times. */
static void blink_win(void)
{
    for (int i = 0; i < WIN_BLINKS; i++) {
        leds = 0b1111;
        vTaskDelay(WIN_BLINK_MS);
        leds = 0b0000;
        vTaskDelay(WIN_BLINK_MS);
    }
}

/* Start a new game: the first pattern, no old press, the rotation timed from now. */
static void new_game(uint8_t *pattern, TickType_t *next_step)
{
    *pattern = HITBIT_START;
    xSemaphoreTake(press_sem, 0);       /* forget a press made before the game started */
    *next_step = xTaskGetTickCount() + HITBIT_PERIOD;
}

/*-------------------------------------------------------------------------+
| Task: hitbit - Hit Bit game (Part 3: Simão Silva)
| Rotates the bit pattern across LED1-4 every period and judges each
| joystick press: a lit LED4 clears that bit, a dark one adds a bit.
| Clearing the last bit is a win: the LEDs blink and a new game starts.
+--------------------------------------------------------------------------*/
void vHitBitTask(void *pvParameters)
{
    config_t c;
    uint8_t pattern;
    TickType_t next_step;               /* tick of the next rotation */

    new_game(&pattern, &next_step);
    for (;;) {
        config_get(&c);
        if (!c.hb) {                    /* turned off: clean up, then stop here */
            leds = 0;
            vTaskSuspend(NULL);         /* adhb 1 resumes the task from this line */
            new_game(&pattern, &next_step);
            continue;
        }
        leds = pattern;
        if (xSemaphoreTake(press_sem, ticks_until(next_step)) == pdTRUE) {
            pattern = hit_or_miss(pattern);     /* next_step unchanged: the beat goes on */
            if (pattern == 0) {         /* every bit cleared: a win */
                blink_win();
                new_game(&pattern, &next_step);
            }
        } else {
            pattern = rotate(pattern);
            next_step += HITBIT_PERIOD;
        }
    }
}
