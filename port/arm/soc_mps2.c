/**
 * @file soc_mps2.c
 * The MPS2 AN505 under the Cortex-M port (QEMU): no clocks to set up (SYSCLK 20 MHz is
 * what the model runs), the tick on CMSDK TIMER0 as an alarm against the dual timer's
 * free running count (so that tickless idle and the catch-up work as on the RP2350), the
 * 64 bit run time from that count, reset through SYSRESETREQ with the cause kept in a
 * word that survives it, the CMSDK watchdog. Empty for any other SoC.
 */

#include "rtos.h"
#include "rtos_kernel.h"
#include "uart.h"

#if defined(PORT_SOC_MPS2)

#define CYCLES_PER_TICK     (SOC_SYSCLK_HZ / RTOS_CFG_TICK_HZ)
#if SOC_SYSCLK_HZ % RTOS_CFG_TICK_HZ != 0
# error RTOS_CFG_TICK_HZ does not divide SYSCLK exactly
#endif

/* The reset cause as the previous run left it: QEMU has no register for it. */
#define CAUSE_SOFTWARE      0x5F72E5E7ul
#define CAUSE_WDT_ARMED     0x5F57D067ul
static uint32_t _resetMark __attribute__((section(".noinit")));
static uint32_t _cause;

static uint32_t _nextTick;
static uint32_t _tickInterrupts;
static uint32_t _wdtTimeoutMs;
static uint32_t _runHi, _runLast;           /* the 32 bit count extended to 64 */


/* ---- early setup --------------------------------------------------------------------- */

void rtos_port_earlyInit(void)
{
    /* The reset cause: the mark the run before left, consumed here. */
    _cause = _resetMark == CAUSE_SOFTWARE ? RTOS_RESET_SOFTWARE
           : _resetMark == CAUSE_WDT_ARMED ? RTOS_RESET_WATCHDOG : RTOS_RESET_POWER_ON;
    _resetMark = 0;

    /* The time base: the dual timer's first half, 32 bit, periodic from 0xFFFFFFFF. */
    DUAL_CONTROL = 0;
    DUAL_LOAD = 0xFFFFFFFFul;
    DUAL_CONTROL = DUAL_CONTROL_ENABLE | DUAL_CONTROL_MODE_PERIODIC | DUAL_CONTROL_SIZE32;

    /* Exception priorities (port_regs.h), faults on their own handlers. */
    SCS_SHPR2 = (uint32_t)PORT_PRIO_SVC << 24;
    SCS_SHPR3 = ((uint32_t)PORT_PRIO_PENDSV << 16) | ((uint32_t)PORT_PRIO_KERNEL << 24);
    SCS_SHCSR |= SHCSR_MEMFAULTENA | SHCSR_BUSFAULTENA | SHCSR_USGFAULTENA | SHCSR_SECUREFAULTENA;

#if RTOS_CFG_STACK_GUARD
    SCS_MPU_MAIR0 = 0x44;
    SCS_MPU_RNR = 0;
    SCS_MPU_RLAR = 0;
    SCS_MPU_CTRL = MPU_CTRL_ENABLE | MPU_CTRL_PRIVDEFENA;
    __asm__ __volatile__ ("dsb\n\tisb" : : : "memory");
#endif
}


/* ---- time ---------------------------------------------------------------------------- */

uint64_t soc_runTimeCounter(void)
{
    /* Interrupts masked by the caller. A wrap of the 32 bit count is a step down by most
       of the range; a small step down is the model's timer jitter (QEMU computes the
       count from its clock and may hand back a slightly earlier value), and the counter
       is held so that it stays monotonic. */
    uint32_t now = soc_now();
    if(now < _runLast)
    {
        if(_runLast - now > 0x80000000ul)
            ++ _runHi;
        else
            now = _runLast;
    }
    _runLast = now;
    return ((uint64_t)_runHi << 32) | now;
}

uint32_t rtos_getTimeUs(void)
{
    const rtos_port_cs_t cs = rtos_port_enterCritical();
    const uint64_t t = soc_runTimeCounter();
    rtos_port_exitCritical(cs);
    return (uint32_t)(t / (SOC_SYSCLK_HZ / 1000000ul));
}


/* ---- tick ---------------------------------------------------------------------------- */

/** Count every tick whose boundary has passed and arm TIMER0 for the next one: the
    timer counts down from VALUE and interrupts at 0, so VALUE is the distance to the
    next boundary. A boundary already passed is counted here, never lost. */
#ifdef MPS2_DEBUG_TIMED
/* Bring-up: the timed list must be a short chain; a cycle is reported before the kernel
   would spin on it. */
static void checkTimedList(void)
{
    rtos_tcb_t *p = rtos_kernel_getTimedHead();
    uint8_t n = 0;
    while(p != NULL  &&  n < 10)
    {
        ++n;
        p = p->pNextTimed;
    }
    if(p != NULL)
    {
        uint8_t i;
        uart_puts("\r\nTIMED LIST CYCLE at tick "); uart_putU32(rtos_getTick()); uart_puts(":");
        p = rtos_kernel_getTimedHead();
        for(i = 0; i < 10  &&  p != NULL; ++i)
        {
            uart_puts(" [task "); uart_putU32(rtos_kernel_taskId(p)); uart_puts(" wakeAt "); uart_putU32(p->wakeAt);
            uart_puts(" flags "); uart_putHex8(p->flags); uart_puts(" next ");
            uart_putU32(p->pNextTimed != NULL ? rtos_kernel_taskId(p->pNextTimed) : 99); uart_putc(']');
            p = p->pNextTimed;
        }
        uart_puts("\r\n");
        rtos_port_halt();
    }
}
#else
# define checkTimedList() ((void)0)
#endif

static void countTicks(void)
{
    for(;;)
    {
        uint32_t now;
        while((int32_t)(soc_now() - _nextTick) >= 0)
        {
            _nextTick += CYCLES_PER_TICK;
            checkTimedList();
            rtos_tickFromIsr();
        }
        /* Arm for the next boundary; time passes while we do, and a boundary that passed
           between the count and the arming would otherwise wait a full wrap of the
           counter (the model's clock jitters too): once more in that case. */
        now = soc_now();
        if((int32_t)(_nextTick - now) > 0)
        {
            CMSDK_TIMER_VALUE(SOC_TIMER0_BASE) = _nextTick - now;
            break;
        }
    }
}

static void tickIsr(void)
{
    ++ _tickInterrupts;
    CMSDK_TIMER_INTSTATUS(SOC_TIMER0_BASE) = 1;
    countTicks();
}

uint32_t rtos_port_tickInterrupts(void)
{
    return _tickInterrupts;
}

void rtos_port_startTimer(void)
{
    _nextTick = soc_now() + CYCLES_PER_TICK;
    CMSDK_TIMER_CTRL(SOC_TIMER0_BASE) = 0;
    CMSDK_TIMER_RELOAD(SOC_TIMER0_BASE) = 0xFFFFFFFFul;   /* never reached: VALUE is re-armed by hand */
    CMSDK_TIMER_VALUE(SOC_TIMER0_BASE) = CYCLES_PER_TICK;
    rtos_port_attachInterrupt(IRQ_TIMER0, tickIsr);
    CMSDK_TIMER_CTRL(SOC_TIMER0_BASE) = CMSDK_TIMER_CTRL_EN | CMSDK_TIMER_CTRL_IRQEN;
}

#if RTOS_CFG_TICKLESS
void rtos_port_idleSleepTicks(rtos_tick_t ticks)
{
    const rtos_port_cs_t cs = rtos_port_enterCritical();
    uint32_t n = ticks == RTOS_FOREVER ? 1000ul : (uint32_t)ticks;
    uint32_t zero = 0, lvl = PORT_BASEPRI_CRITICAL;

    /* Never past half the watchdog timeout, never more than 1000 ticks (the catch-up
       compares 32 bit differences as signed values). */
    if(_wdtTimeoutMs != 0  &&  n > _wdtTimeoutMs * RTOS_CFG_TICK_HZ / 2000ul)
        n = (uint32_t)(_wdtTimeoutMs * RTOS_CFG_TICK_HZ / 2000ul);
    if(n > 1000ul)
        n = 1000ul;
    if(n > 1)
        CMSDK_TIMER_VALUE(SOC_TIMER0_BASE) = _nextTick + (n - 1u) * CYCLES_PER_TICK - soc_now();

    /* wfi wakes only for an interrupt that would preempt with PRIMASK clear: one that
       BASEPRI masks does not wake it. So the sleep is held closed by PRIMASK with BASEPRI
       at 0, wfi wakes on any pending interrupt, and the section is restored (BASEPRI
       first, then PRIMASK off) before the ticks that passed are counted and the handler
       of the interrupt that woke us runs (rtos_tickFromIsr once each, porting.md's rule). */
    __asm__ __volatile__ ("cpsid i\n\tmsr basepri, %0\n\tdsb\n\twfi\n\tisb\n\tmsr basepri, %1\n\tcpsie i"
                          : : "r"(zero), "r"(lvl) : "memory");
    countTicks();
    rtos_kernel_isrTailInline();                /* a caught up tick may have readied a task */
    rtos_port_exitCritical(cs);
}
#endif


/* ---- reset, watchdog ----------------------------------------------------------------- */

void rtos_port_reset(void)
{
    _resetMark = CAUSE_SOFTWARE;
    __asm__ __volatile__ ("dsb" : : : "memory");
    SCS_AIRCR = (0x05FAul << 16) | (1ul << 2);      /* VECTKEY, SYSRESETREQ */
    for(;;)
        ;
}

void rtos_port_resetToBootloader(void)
{
    rtos_port_reset();                              /* no loader to go to in the model */
}

uint8_t rtos_port_getResetCause(void)
{
    return (uint8_t)_cause;
}

void rtos_port_wdtStart(uint32_t timeoutMs)
{
    /* The CMSDK watchdog resets at the second timeout it reaches with its interrupt still
       pending, so the load is half the timeout; the interrupt itself goes nowhere (its
       line is not enabled in the NVIC). */
    const uint32_t load = timeoutMs * (SOC_SYSCLK_HZ / 1000ul) / 2ul;
    _wdtTimeoutMs = timeoutMs;
    _resetMark = CAUSE_WDT_ARMED;
    WDOG_LOCK = WDOG_UNLOCK;
    WDOG_LOAD = load;
    WDOG_CONTROL = WDOG_CONTROL_INTEN | WDOG_CONTROL_RESEN;
}

void rtos_port_wdtKick(void)
{
    WDOG_INTCLR = 1;                                /* clears the interrupt and reloads */
}

#else
typedef int soc_mps2_unused_t;
#endif  /* PORT_SOC_MPS2 */
