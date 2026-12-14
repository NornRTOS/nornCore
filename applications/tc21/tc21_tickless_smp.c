/**
 * @file tc21_tickless_smp.c
 * Test case 21: tickless idle in an SMP build (RTOS_CFG_SMP with RTOS_CFG_TICKLESS). Only
 * core 0 counts ticks. A task pinned to core 1 starts the application timer from there,
 * so that its interrupt lands on core 1, and for every interrupt measures a short
 * rtos_delay in ticks and in microseconds; a task pinned to core 0 measures its own
 * period. Core 0 is otherwise idle and sleeps past the tick whenever core 1 is idle too,
 * with the kernel lock let go. The interrupt on core 1 ends its idle while core 0 sleeps:
 * core 1 wakes core 0 and waits until the ticks are counted (rtos_kernel_coreWaking), so
 * the delay is computed from a current tick count. With a stale count the delay would end
 * at the catch-up, almost at once: the microsecond check catches that, the tick check
 * alone would not. The tick interrupt count proves the sleeps were tickless.
 *
 * Prints
 *     tc21 rounds=100 irqs=... delay_ticks=7..8 delay_us=... pace_us=... ticks=... tick_irqs=...
 *     RESULT tc21 PASS
 */

#include "rtos.h"
#include "uart.h"
#include "board.h"
#include "testresult.h"

#define TASK_PACE       1                               /* core 0 */
#define TASK_WORK       2                               /* core 1 */

#define APPL_IRQ_HZ     50ul
#if !BOARD_APP_TIMER_HZ_IS_EXACT(APPL_IRQ_HZ)
# error APPL_IRQ_HZ is not an exact rate of the application timer
#endif
#define ROUNDS          100u
#define WORK_DELAY_MS   7u
#define PACE_MS         50u

#if !RTOS_CFG_SMP || !RTOS_CFG_SMP_AFFINITY || !RTOS_CFG_TICKLESS
# error tc21 needs RTOS_CFG_SMP, RTOS_CFG_SMP_AFFINITY and RTOS_CFG_TICKLESS (rtos_config.h)
#endif

RTOS_STACK(_stackPace, RTOS_STACK_DEFAULT);
RTOS_STACK(_stackWork, RTOS_STACK_DEFAULT);

static rtos_sem_t _sem;
static volatile uint32_t _irqs, _irqCores;
static volatile uint32_t _paces, _paceMinUs = 0xFFFFFFFFul, _paceMaxUs;

RTOS_ISR(BOARD_APP_TIMER_VECT)
{
    ++ _irqs;
    _irqCores |= 1ul << rtos_port_coreId();
    rtos_semGiveFromIsr(&_sem);
}

static void pace(void *arg)
{
    uint32_t last = rtos_getTimeUs();
    (void)arg;
    for(;;)
    {
        uint32_t now, period;
        rtos_delay(RTOS_MS(PACE_MS));
        now = rtos_getTimeUs();
        period = now - last;
        last = now;
        if(_paces > 0)
        {
            if(period < _paceMinUs) _paceMinUs = period;
            if(period > _paceMaxUs) _paceMaxUs = period;
        }
        ++ _paces;
    }
}

static void work(void *arg)
{
    uint32_t round, tickMin = 0xFFFFFFFFul, tickMax = 0, usMin = 0xFFFFFFFFul, usMax = 0;
    uint32_t ticks0, tickIrqs0, ticks, tickIrqs;
    (void)arg;

    board_appTimerStart(APPL_IRQ_HZ);                   /* from this core: its interrupt lands here */
    (void)rtos_semTake(&_sem, RTOS_FOREVER);
    ticks0 = rtos_getTick();
    tickIrqs0 = rtos_port_tickInterrupts();
    for(round = 0; round < ROUNDS; ++round)
    {
        uint32_t t0, u0, dt, du;
        (void)rtos_semTake(&_sem, RTOS_FOREVER);        /* ends this core's idle while core 0 sleeps */
        t0 = rtos_getTick();
        u0 = rtos_getTimeUs();
        rtos_delay(RTOS_MS(WORK_DELAY_MS));
        dt = rtos_getTick() - t0;
        du = rtos_getTimeUs() - u0;
        if(dt < tickMin) tickMin = dt;
        if(dt > tickMax) tickMax = dt;
        if(du < usMin) usMin = du;
        if(du > usMax) usMax = du;
    }
    ticks = rtos_getTick() - ticks0;
    tickIrqs = rtos_port_tickInterrupts() - tickIrqs0;

    tc_expect("interrupt on core 1 only", _irqCores == 2ul);
    /* A delay of n ticks ends at the n-th tick boundary: n or n + 1 ticks by the count,
       one more in QEMU, whose two emulated cores run in turns (TC_TOLERANCE_PERMILLE says). */
    tc_expectRange("delay ticks min", tickMin, WORK_DELAY_MS, WORK_DELAY_MS + 1u + (TC_TOLERANCE_PERMILLE > 5u));
    tc_expectRange("delay ticks max", tickMax, WORK_DELAY_MS, WORK_DELAY_MS + 1u + (TC_TOLERANCE_PERMILLE > 5u));
    tc_expectRange("delay us min", usMin, (WORK_DELAY_MS - 1u) * 1000ul - 500ul, WORK_DELAY_MS * 1000ul + 2500ul);
    tc_expectRange("delay us max", usMax, (WORK_DELAY_MS - 1u) * 1000ul - 500ul, WORK_DELAY_MS * 1000ul + 2500ul);
    tc_expectRange("paces", _paces, ROUNDS * 1000ul / APPL_IRQ_HZ / PACE_MS / 2u, ROUNDS * 1000ul / APPL_IRQ_HZ / PACE_MS + 2u);
    tc_expectRange("pace us min", _paceMinUs, PACE_MS * 1000ul - 1500ul, PACE_MS * 1000ul + 3000ul);
    tc_expectRange("pace us max", _paceMaxUs, PACE_MS * 1000ul - 1500ul, PACE_MS * 1000ul + 3000ul);
    tc_expect("tickless (tick interrupts well below the ticks)", tickIrqs * 3ul < ticks);

    uart_puts("tc21 rounds=");      uart_putU32(ROUNDS);
    uart_puts(" irqs=");            uart_putU32(_irqs);
    uart_puts(" delay_ticks=");     uart_putU32(tickMin); uart_puts(".."); uart_putU32(tickMax);
    uart_puts(" delay_us=");        uart_putU32(usMin); uart_puts(".."); uart_putU32(usMax);
    uart_puts(" paces=");           uart_putU32(_paces);
    uart_puts(" pace_us=");         uart_putU32(_paceMinUs); uart_puts(".."); uart_putU32(_paceMaxUs);
    uart_puts(" ticks=");           uart_putU32(ticks);
    uart_puts(" tick_irqs=");       uart_putU32(tickIrqs);
    uart_puts("\r\n");
    tc_finish("tc21");
}

int main(void)
{
    uart_init(UART_BAUD_DEFAULT);
    uart_puts("\r\nnornOS " RTOS_VERSION " tc21_tickless_smp\r\n");

    rtos_init();
    rtos_semInit(&_sem, 0);
    rtos_createTask(TASK_PACE, pace, NULL, _stackPace, sizeof(_stackPace));
    rtos_createTask(TASK_WORK, work, NULL, _stackWork, sizeof(_stackWork));
    rtos_setAffinity(TASK_PACE, 1u);
    rtos_setAffinity(TASK_WORK, 1u << 1);
    rtos_start();
    return 0;
}
