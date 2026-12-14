/**
 * @file tc24_power.c
 * Test case 24: the sleeps of hal/power.h on the RP2350 (hal/arm/power.c) and the STM32F4
 * (hal/arm/power_stm32f4.c). A fresh start sleeps lightly three times (300 ms, the
 * processor waiting on the LPOSC with the crystal stopped; Stop mode on the F4, woken by
 * the RTC): the always-on timer must say 300 ms plus the wake-up's few milliseconds, the
 * tick must have followed (it also counts the USB console's re-attachment, 150 ms of
 * detachment inside the sleep's critical section), and the console must come back;
 * then it leaves a record in POWER_RTC_DATA and sleeps deeply for 2 s. Every wake-up is a
 * reset: the cause must be RTOS_RESET_DEEP_SLEEP, the record intact, and the always-on
 * timer must say about 2 s passed (the ROM's boot is in it). After the third wake-up the
 * verdict; the light sleeps' failures travel in the record. Every wake-up waits 2.5 s
 * before it goes on: the USB console is enumerated afresh after each one and the host
 * needs that long to get the lines (the console's backlog does not survive a deep sleep,
 * SRAM bank 0 is off). Pico 2 W and Black Pill F401 (there POWER_RTC_DATA travels in the
 * RTC's backup registers, and the light sleep's ticks are 300 plus the console's 175 ms).
 *
 * Prints
 *     tc24 fresh start, cause 2
 *     tc24 light sleep 1: 300 ms by the timer, 300 ticks
 *     ...
 *     tc24 wake 3: cause 6, 2041 ms since the sleep began
 *     RESULT tc24 PASS
 */

#include "rtos.h"
#include "uart.h"
#include "power.h"
#include "testresult.h"

#define TASK_MAIN       1
#define MAGIC           0x50574D31ul
/* Longer sleeps from the command line, for the paths a short one does not take (on the
   STM32F4 beyond 32 s: the light sleep in legs, the deep sleep on the RTC's alarm):
   EXTRA_CFLAGS="-DLIGHT_MS=35000ul -DDEEP_MS=35000ul" MON_SECS_tc24=270. */
#ifndef LIGHT_MS
# define LIGHT_MS       300ul
#endif
#ifndef DEEP_MS
# define DEEP_MS        2000ul
#endif
#ifndef LIGHT_SLEEPS
# define LIGHT_SLEEPS   3u          /* more of them for a soak: -DLIGHT_SLEEPS=20u */
#endif
#define DEEP_SLEEPS     3u

typedef struct
{
    uint32_t magic;
    uint32_t wakes;
    uint32_t failures;              /* of the light sleeps, carried across the deep ones */
    uint32_t lposcPeriod;           /* power_slowClockPeriod() at the fresh start */
    uint64_t sleepBeganMs;
} record_t;

static POWER_RTC_DATA record_t _rec;
RTOS_STACK(_stack, RTOS_STACK_DEFAULT);

static void sleepDeep(void)
{
    _rec.sleepBeganMs = power_timeMs();
    uart_puts("tc24 deep sleep "); uart_putU32(DEEP_MS); uart_puts(" ms (");
    uart_putU32(_rec.wakes + 1u); uart_putc('/'); uart_putU32(DEEP_SLEEPS); uart_puts(")\r\n");
    power_deepSleep(DEEP_MS);
}

static void taskMain(void *arg)
{
    const uint8_t cause = rtos_getResetCause();
    (void)arg;

    if(cause != RTOS_RESET_DEEP_SLEEP  ||  _rec.magic != MAGIC)
    {
        uint32_t i;
        uart_puts("tc24 fresh start, cause "); uart_putU32(cause); uart_puts("\r\n");
        rtos_delay(RTOS_MS(2500));                      /* the host's turn: the console enumerated before the sleeps */
        _rec.magic = MAGIC;
        _rec.wakes = 0;
        _rec.failures = 0;
        _rec.lposcPeriod = power_slowClockPeriod();
        uart_puts("tc24 slow clock period "); uart_putU32(_rec.lposcPeriod >> 19); uart_puts(" us (Q13.19 "); uart_putU32(_rec.lposcPeriod); uart_puts(")\r\n");
        tc_expectRange("lposc period us", _rec.lposcPeriod >> 19, 25, 36);
        for(i = 1; i <= LIGHT_SLEEPS; ++i)
        {
            const rtos_tick_t t0 = rtos_getTick();
            const uint32_t slept = power_lightSleep(LIGHT_MS);
            const uint32_t ticks = rtos_getTick() - t0;
            uart_puts("tc24 light sleep "); uart_putU32(i); uart_puts(": "); uart_putU32(slept);
            uart_puts(" ms by the timer, "); uart_putU32(ticks); uart_puts(" ticks\r\n");
            tc_expectRange("light sleep by the timer", slept, LIGHT_MS, LIGHT_MS + 20u);    /* the wake-up: crystal, PLL */
            tc_expectRange("light sleep by the tick", ticks, LIGHT_MS, LIGHT_MS + 250u);   /* plus the console's detachment */
            /* A long sleep right after the console's re-attachment leaves the host in the
               middle of its enumeration with a device that does not answer: it gives the
               port up (seen with the Pico 2 W, 35 s). The host's turn first, then. */
            rtos_delay(RTOS_MS(LIGHT_MS > 1000ul ? 2500 : 50));
        }
        _rec.failures = tc_failures;
        rtos_delay(RTOS_MS(2500));                      /* the host's turn before the first deep sleep */
        sleepDeep();
    }

    ++ _rec.wakes;
    {
        const uint32_t since = (uint32_t)(power_timeMs() - _rec.sleepBeganMs);
        uart_puts("tc24 wake "); uart_putU32(_rec.wakes); uart_puts(": cause "); uart_putU32(cause);
        uart_puts(", "); uart_putU32(since); uart_puts(" ms since the sleep began\r\n");
        tc_expect("woke from deep sleep", cause == RTOS_RESET_DEEP_SLEEP);
        tc_expectRange("slept as long as asked (the boot included)", since, DEEP_MS, DEEP_MS + 500ul);
        _rec.failures += tc_failures;
        rtos_delay(RTOS_MS(2500));                      /* the host's turn: the console enumerated, the lines out */
    }
    if(_rec.wakes < DEEP_SLEEPS)
        sleepDeep();

    tc_failures = (uint8_t)_rec.failures;
    uart_puts("tc24 wakes="); uart_putU32(_rec.wakes); uart_puts(" failures="); uart_putU32(_rec.failures);
    uart_puts(" slow clock period us="); uart_putU32(_rec.lposcPeriod >> 19); uart_puts("\r\n");
    _rec.magic = 0;                                     /* the next boot is a fresh start */
    tc_finish("tc24");
}

int main(void)
{
    uart_init(UART_BAUD_DEFAULT);
    uart_puts("\r\nnornOS " RTOS_VERSION " tc24_power\r\n");

    rtos_init();
    rtos_createTask(TASK_MAIN, taskMain, NULL, _stack, sizeof(_stack));
    rtos_start();
    return 0;
}
