/**
 * @file tc22_systick_smp.c
 * Test case 22: SysTick in an SMP build (RTOS_CFG_SMP). SysTick is a per core exception
 * outside the NVIC table, and until 2026-12-09 the SMP build's vector table left it on
 * the single core entry: its handler ran without the kernel lock, and a switch its tail
 * asked for waited for the next interrupt on that core. The probe task starts the high
 * resolution timer (SysTick, hal/arm/board.c) from core 1 and then from core 0, so the
 * exception lands on each core in turn; the handler records whether this core holds the
 * lock and notifies the task, which measures the time from the interrupt to its own run.
 * Without the fix the lock is missing in every interrupt, and the latency on core 1 is a
 * whole SysTick period (nothing else interrupts an idle core 1), on core 0 up to a tick.
 * Pico 2 W only: the SMP port with SysTick.
 *
 * Prints
 *     tc22 irqs=1000 lock_miss=0 latency_us core1 avg/max 3/6 core0 3/7
 *     RESULT tc22 PASS
 */

#include "rtos.h"
#include "uart.h"
#include "board.h"
#include "testresult.h"

#define TASK_PROBE      1
#define PROBE_HZ        2000ul
#define ROUNDS          500u
#define LATENCY_MAX_US  100ul

#if !RTOS_CFG_SMP || !RTOS_CFG_SMP_AFFINITY
# error tc22 needs RTOS_CFG_SMP and RTOS_CFG_SMP_AFFINITY (rtos_config.h)
#endif

RTOS_STACK(_stackProbe, RTOS_STACK_DEFAULT);
static volatile uint32_t _irqs, _irqCores, _lockMiss, _irqUs;

RTOS_ISR(BOARD_HIRES_TIMER_VECT)
{
    _irqUs = rtos_getTimeUs();
    ++ _irqs;
    _irqCores |= 1ul << rtos_port_coreId();
    if(!rtos_port_lockHeld[rtos_port_coreId()])
        ++ _lockMiss;
    rtos_notifyFromIsr(TASK_PROBE, 1, RTOS_NOTIFY_INC);
}

/** The timer on \a core: the task moves there first, since SysTick is the calling core's. */
static void phase(uint8_t core, uint32_t *pAvg, uint32_t *pMax)
{
    uint32_t i, sum = 0, max = 0, lat;
    rtos_setAffinity(TASK_PROBE, (uint8_t)(1u << core));
    rtos_delay(RTOS_MS(5));
    _irqCores = 0;
    board_hiresTimerStart(PROBE_HZ);
    for(i = 0; i < ROUNDS; ++i)
    {
        tc_expect("notified in time", rtos_notifyTake(RTOS_MS(100)));
        lat = rtos_getTimeUs() - _irqUs;
        sum += lat;
        if(lat > max)
            max = lat;
    }
    board_hiresTimerStop();
    tc_expect(core == 1 ? "interrupts on core 1 only" : "interrupts on core 0 only", _irqCores == (1ul << core));
    tc_expectRange(core == 1 ? "latency core 1" : "latency core 0", max, 0, LATENCY_MAX_US);
    *pAvg = sum / ROUNDS;
    *pMax = max;
}

static void probe(void *arg)
{
    uint32_t avg1, max1, avg0, max0;
    (void)arg;
    phase(1, &avg1, &max1);
    phase(0, &avg0, &max0);
    tc_expect("lock held in every interrupt", _lockMiss == 0);
    tc_expectRange("interrupts", _irqs, 2ul * ROUNDS, 2ul * ROUNDS + 4ul);

    uart_puts("tc22 irqs=");          uart_putU32(_irqs);
    uart_puts(" lock_miss=");         uart_putU32(_lockMiss);
    uart_puts(" latency_us core1 avg/max "); uart_putU32(avg1); uart_putc('/'); uart_putU32(max1);
    uart_puts(" core0 ");             uart_putU32(avg0); uart_putc('/'); uart_putU32(max0);
    uart_puts("\r\n");
    tc_finish("tc22");
}

int main(void)
{
    uart_init(UART_BAUD_DEFAULT);
    uart_puts("\r\nnornOS " RTOS_VERSION " tc22_systick_smp\r\n");

    rtos_init();
    rtos_createTask(TASK_PROBE, probe, NULL, _stackProbe, sizeof(_stackProbe));
    rtos_start();
    return 0;
}
