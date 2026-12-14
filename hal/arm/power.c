/**
 * @file power.c
 * Sleep on the RP2350 (hal/power.h) through the power manager, POWMAN (datasheet 6.4),
 * and its always-on timer, a 64 bit millisecond counter with an alarm that can power the
 * chip up. The timer runs from the crystal while the chip is awake (12 MHz, started here
 * if the ROM left it stopped) and from the low power oscillator, LPOSC (nominally
 * 32.768 kHz, trimmed at the factory to a few percent), while asleep: before a sleep the
 * LPOSC is measured against the crystal with the clock block's frequency counter (33 ms,
 * 0.1 %, the tasks keep running meanwhile) and the timer's divider set to it, the way the
 * ESP32 variant calibrates its RC clock.
 *
 * Deep sleep (power_deepSleep): the alarm set, the marker for the reset cause left in a
 * POWMAN scratch register, the state P1.x requested with the switched core (processors,
 * bus, peripherals), the XIP cache and SRAM bank 0 off and SRAM bank 1 kept, which holds
 * POWER_RTC_DATA (port/arm/rp2350.ld, "retain"), then wfi with SLEEPDEEP: POWMAN waits for
 * the processor to sleep and cuts the power. The alarm powers the core up again and the
 * ROM boots the image from flash as after any reset; rtos_port_getResetCause reads the
 * marker and HAD_SWCORE_PD as RTOS_RESET_DEEP_SLEEP (port/arm/soc_rp2350.c).
 *
 * Light sleep (power_lightSleep): the system clock onto the crystal, both PLLs down, the
 * USB clock off, the alarm set, then the reference clock onto the LPOSC and the crystal
 * stopped: the processor waits in wfi at 32 kHz, nothing else runs (the ring oscillator is
 * off too), RAM and registers stay. This is the datasheet's sleep from the LPOSC (6.5.2;
 * pico-extras sleep_goto_sleep_until with the LPOSC as its source). The crystal's DORMANT
 * mode would stop the LPOSC-driven logic as well and is woken by the AON timer only on
 * paper here: tried 2026-12-10, the chip never came back. The alarm's interrupt ends the
 * wait, the crystal is started again, the port's clock bring-up puts the PLL back
 * (rtos_port_clocksRestore), TIMER0 is moved forward by what the always-on timer counted
 * and the ticks owed are counted (rtos_port_timeAdvance, which also runs the kernel's
 * tail, so the tasks the ticks readied are switched to when the critical section ends),
 * the USB console is started again (it re-enumerates). The watchdog stops with the clocks
 * and needs nothing; the tick generators are started again by the clock bring-up. One core
 * builds, neither SMP nor AMP: the other core would have to sleep too; and the radio must
 * be stopped by the application first. On the board: 5-7 ms from the alarm to the task, 46 ms from the alarm
 * to main() after a deep sleep, the LPOSC at 29.8 kHz (tc24, 2026-12-10).
 */

#include "rtos.h"
#include "uart.h"
#include "power.h"

/* The chip's clocks and its power belong to both cores, so who may call what is decided
   at build time (hal/power.h, "Two cores"):
   - RTOS_CFG_SMP: nothing here. The other core would have to be parked and its clock
     stopped too, which is not built; the functions are absent and a use fails to link.
   - core 1 of an AMP pair: nothing here. Core 0 owns the clocks and the power manager.
   - core 0 of an AMP pair: no light sleep (LIGHT_SLEEP below): core 1 would run on at
     32 kHz with its tick alarm on a timer that stands still and is then moved. Deep sleep
     stays: it ends in a reset of both cores. */
#if defined(PORT_SOC_RP2350) && !RTOS_CFG_SMP && !PORT_IS_AMP_CORE1
#define LIGHT_SLEEP         (!PORT_IS_AMP_CORE0)

#define LPOSC_NOMINAL_HZ    32768ul
#define CAL_US              20000ul
#define CAL_FRACT           19              /* power_slowClockPeriod: Q13.19 microseconds */
#define ADVANCE_STEP_US     1000000ul       /* the tick's catch-up after a sleep, per critical section */
/* Power states as POWMAN counts them (bit set = domain on): SRAM bank 1, SRAM bank 0, the
   XIP cache, the switched core. */
#define DOMAIN_SRAM1        (1u << 0)
#define DOMAIN_SRAM0        (1u << 1)
#define DOMAIN_XIP          (1u << 2)
#define DOMAIN_SWCORE       (1u << 3)
#define STATE_SLEEP         DOMAIN_SRAM1    /* POWER_RTC_DATA lives in bank 1 */

#if LIGHT_SLEEP
void uart_usbRestart(void) __attribute__((weak));   /* hal/arm/usb_cdc.c; absent with a UART console */
#endif
void uart_usbDetach(void) __attribute__((weak));    /* the same: off the bus before a deep sleep */

static uint32_t _lposcHz;                   /* 0 until measured */


static void powmanSet(uint32_t off, uint32_t bits) { SOC_SET(SOC_POWMAN_BASE + off) = POWMAN_PASSWORD | bits; }
static void powmanClr(uint32_t off, uint32_t bits) { SOC_CLR(SOC_POWMAN_BASE + off) = POWMAN_PASSWORD | bits; }

static uint64_t timeRead(void)
{
    uint32_t hi = POWMAN_READ_TIME_UPPER, lo;
    for(;;)
    {
        uint32_t again;
        lo = POWMAN_READ_TIME_LOWER;
        again = POWMAN_READ_TIME_UPPER;
        if(again == hi)
            break;
        hi = again;
    }
    return ((uint64_t)hi << 32) | lo;
}

/** The timer's source switched while it runs, as the datasheet has it (12.10.5: the new
    tick is synchronised to the current one within a tick, the time is kept): USE_x written,
    USING_x waited for. Stopping the timer around the switch is not needed, and a switch
    requested while the timer stands still was seen to never complete. */
static void timerSwitch(uint32_t useBit, uint32_t usingBit)
{
    if((POWMAN_TIMER & POWMAN_TIMER_RUN) == 0)
    {
        uint8_t i;
        for(i = 0; i < 4; ++i)                  /* never started: from 0 */
            POWMAN_SET_TIME(i) = POWMAN_PASSWORD;
        powmanSet(POWMAN_OFF_TIMER, POWMAN_TIMER_RUN);
    }
    if(POWMAN_TIMER & usingBit)
        return;
    powmanSet(POWMAN_OFF_TIMER, useBit);
    while((POWMAN_TIMER & usingBit) == 0)
        ;
}

/** The timer on the crystal. The crystal divider is written only while the timer is not
    on the crystal (12.10.5.3); it is the reset value anyway for a 12 MHz crystal. */
static void timerOnXosc(void)
{
    if((POWMAN_TIMER & POWMAN_TIMER_USING_XOSC) == 0)
    {
        POWMAN_XOSC_FREQ_KHZ_INT = POWMAN_PASSWORD | (SOC_XOSC_HZ / 1000ul);
        POWMAN_XOSC_FREQ_KHZ_FRAC = POWMAN_PASSWORD | 0u;
    }
    timerSwitch(POWMAN_TIMER_USE_XOSC, POWMAN_TIMER_USING_XOSC);
}

/** The LPOSC against the crystal: the frequency counter of the clock block counts it for
    2^15 microseconds of clk_ref (the crystal), the result in kHz with five fraction bits
    (31 Hz, 0.1 %). Hardware does the counting, so interrupts stay on. The AON timer's
    divider wants at least 2 kHz, so the timer itself cannot count the cycles. */
static uint32_t lposcMeasure(void)
{
    CLK_FC0_REF_KHZ = SOC_XOSC_HZ / 1000ul;
    CLK_FC0_MIN_KHZ = 0;
    CLK_FC0_MAX_KHZ = 0x1FFFFFFul;
    CLK_FC0_INTERVAL = 15;
    CLK_FC0_SRC = CLK_FC0_SRC_LPOSC;
    while((CLK_FC0_STATUS & (CLK_FC0_STATUS_DONE | CLK_FC0_STATUS_DIED)) == 0)
        ;
    {
        const uint32_t r = CLK_FC0_RESULT;              /* kHz << 5 */
        CLK_FC0_SRC = 0;
        if(r == 0  ||  (CLK_FC0_STATUS & CLK_FC0_STATUS_DIED))
            return LPOSC_NOMINAL_HZ;                    /* no count: the nominal rate rather than nothing */
        return (r * 1000ul + 16u) >> 5;
    }
}

/** The timer onto the LPOSC at the measured rate, keeping its time: the crystal is about
    to stop. The divider is written while the timer is on the crystal (12.10.5.1). */
static void timerOnLposc(void)
{
    POWMAN_LPOSC_FREQ_KHZ_INT = POWMAN_PASSWORD | (_lposcHz / 1000ul);
    POWMAN_LPOSC_FREQ_KHZ_FRAC = POWMAN_PASSWORD | ((_lposcHz % 1000ul) * 65536ul / 1000ul);
    timerSwitch(POWMAN_TIMER_USE_LPOSC, POWMAN_TIMER_USING_LPOSC);
}

/** The alarm at \a ms of the timer, as a power-up (and wake-up) event. */
static void alarmAt(uint64_t ms)
{
    uint8_t i;
    powmanSet(POWMAN_OFF_INTE, POWMAN_INTE_TIMER);
    powmanClr(POWMAN_OFF_TIMER, POWMAN_TIMER_ALARM_ENAB);
    for(i = 0; i < 4; ++i)
        POWMAN_ALARM_TIME(i) = POWMAN_PASSWORD | (uint32_t)((ms >> (48 - 16 * i)) & 0xFFFFul);
    powmanClr(POWMAN_OFF_TIMER, POWMAN_TIMER_ALARM);
    powmanSet(POWMAN_OFF_TIMER, POWMAN_TIMER_ALARM_ENAB | POWMAN_TIMER_PWRUP_ON_ALARM);
}

#if LIGHT_SLEEP
static void alarmOff(void)
{
    powmanClr(POWMAN_OFF_TIMER, POWMAN_TIMER_ALARM_ENAB | POWMAN_TIMER_PWRUP_ON_ALARM);
    powmanClr(POWMAN_OFF_INTE, POWMAN_INTE_TIMER);
}
#endif

uint64_t power_timeMs(void)
{
    const rtos_port_cs_t cs = rtos_port_enterCritical();
    uint64_t t;
    timerOnXosc();
    t = timeRead();
    rtos_port_exitCritical(cs);
    return t;
}

uint32_t power_slowClockPeriod(void)
{
    if(_lposcHz == 0)
        _lposcHz = lposcMeasure();
    return (uint32_t)(((1000000ull << CAL_FRACT) + _lposcHz / 2u) / _lposcHz);
}

void power_deepSleep(uint32_t ms)
{
    uart_flush();
    if(uart_usbDetach != NULL)
        uart_usbDetach();                               /* the PHY keeps its state through the sleep: off the bus first */
    _lposcHz = lposcMeasure();                          /* fresh for a long sleep */
    (void)rtos_port_enterCritical();                    /* nothing runs after this */
    timerOnXosc();
    timerOnLposc();
    alarmAt(timeRead() + ms);
    POWMAN_SCRATCH(7) = POWMAN_PASSWORD | SCRATCH_DEEP_SLEEP;
    POWMAN_BOOT(0) = POWMAN_PASSWORD;                   /* the ROM boots from flash as after any reset */
    POWMAN_BOOT(1) = POWMAN_PASSWORD;
    POWMAN_BOOT(2) = POWMAN_PASSWORD;
    POWMAN_BOOT(3) = POWMAN_PASSWORD;
    /* The sequencer: SRAM bank 1 as it is through the power-up (kept), bank 0 powered up
       with the core (pico-sdk's powman_configure_wakeup_state for these two states). */
    powmanClr(POWMAN_OFF_SEQ_CFG, POWMAN_SEQ_CFG_HW_PWRUP_SRAM0);
    powmanSet(POWMAN_OFF_SEQ_CFG, POWMAN_SEQ_CFG_HW_PWRUP_SRAM1);
    powmanClr(POWMAN_OFF_STATE, POWMAN_STATE_REQ_IGNORED);
    POWMAN_STATE = POWMAN_PASSWORD | ((~(uint32_t)STATE_SLEEP << POWMAN_STATE_REQ_LSB) & 0xF0ul);   /* a set bit asks for off */
    if(POWMAN_STATE & (POWMAN_STATE_BAD_SW_REQ | POWMAN_STATE_REQ_IGNORED))
    {
        /* Refused (a pending power-up request, an impossible state): no sleep. The
           application cannot continue either (the kernel is stopped), so a reset. */
        POWMAN_SCRATCH(7) = POWMAN_PASSWORD;
        rtos_port_reset();
    }
    SCS_SCR |= SCR_SLEEPDEEP;
    for(;;)
        __asm__ __volatile__ ("dsb\n\twfi" : : : "memory");   /* POWMAN cuts the power from here */
}

#if LIGHT_SLEEP
/** The alarm's interrupt: it only has to be taken (the alarm is already off, alarmOff).
    Taken after the critical section of power_lightSleep ends. */
static void alarmIsr(void)
{
    powmanClr(POWMAN_OFF_TIMER, POWMAN_TIMER_ALARM);
}

/** The sleep itself, from SRAM: the processor's clock is about to be the LPOSC, 32 kHz,
    where every flash fetch is a long wait, so what runs at that rate calls nothing and
    touches no flash. Enters with clk_sys on clk_ref and clk_ref on the crystal, the PLLs
    and the ring oscillator down, the alarm set; leaves awake with clk_ref on the ring
    oscillator and the crystal still stopped, as after a reset. The crystal is not to be
    trusted when its start-up counter says so: stopped for half a minute it takes longer
    than stopped for 300 ms. With clk_ref put onto it right after the counter, three runs
    of 35 s sleeps out of eight never came back from a sleep (2026-12-14); woken this way,
    20 sleeps in a row did. clockInit proves the crystal with the PLL's lock before it
    uses it, as at boot. */
static void __attribute__((section(".ramfunc"), noinline)) sleepAtLposc(void)
{
    uint32_t zero = 0, lvl = PORT_BASEPRI_CRITICAL;
    CLK_REF_CTRL = (CLK_REF_CTRL & ~3ul) | CLK_REF_SRC_LPOSC;
    while((CLK_REF_SELECTED & (1ul << CLK_REF_SRC_LPOSC)) == 0)
        ;
    XOSC_CTRL = XOSC_CTRL_FREQ_1_15MHZ | XOSC_CTRL_DISABLE;
    SCS_SCR |= SCR_SLEEPDEEP;
    /* wfi wakes only for an interrupt that would preempt with PRIMASK clear, not for one
       that BASEPRI masks (the alarm's is at the kernel level): PRIMASK holds the section
       closed, BASEPRI goes to 0 for the wait and comes back first (port/arm/soc_rp2350.c,
       the idle sleep does the same). Until the alarm status is set: any other interrupt that
       wakes wfi is simply slept through. */
    while((POWMAN_TIMER & POWMAN_TIMER_ALARM) == 0)
        __asm__ __volatile__ ("cpsid i\n\tmsr basepri, %0\n\tdsb\n\twfi\n\tisb\n\tmsr basepri, %1\n\tcpsie i"
                              : : "r"(zero), "r"(lvl) : "memory");
    SCS_SCR &= ~SCR_SLEEPDEEP;
    ROSC_CTRL = (ROSC_CTRL & 0xFFFul) | ROSC_CTRL_ENABLE;
    while((ROSC_STATUS & ROSC_STATUS_STABLE) == 0)
        ;
    CLK_REF_CTRL = (CLK_REF_CTRL & ~3ul) | CLK_REF_SRC_ROSC;
    while((CLK_REF_SELECTED & (1ul << CLK_REF_SRC_ROSC)) == 0)
        ;
}

uint32_t power_lightSleep(uint32_t ms)
{
    static bool attached;
    rtos_port_cs_t cs;
    uint64_t t0, t1, us;

    uart_flush();
    if(_lposcHz == 0)
        _lposcHz = lposcMeasure();
    cs = rtos_port_enterCritical();
    if(!attached)
    {
        rtos_port_attachInterrupt(IRQ_POWMAN_TIMER, alarmIsr);
        attached = true;
    }
    timerOnXosc();
    timerOnLposc();
    t0 = timeRead();
    alarmAt(t0 + ms);

    /* The system clock onto the crystal, both PLLs and the USB clock off, the ring
       oscillator off, the tick generator of TIMER0 stopped (TIMER0 stands still through the
       sleep and is moved forward afterwards; a tick alarm that fired or would fire is not to
       wake the sleep) and its pending interrupt taken back. */
    CLK_SYS_CTRL = (CLK_SYS_CTRL & ~1ul) | CLK_SYS_SRC_CLK_REF;
    while((CLK_SYS_SELECTED & (1ul << CLK_SYS_SRC_CLK_REF)) == 0)
        ;
    SOC_CLR(SOC_CLOCKS_BASE + 0x60) = CLK_CTRL_ENABLE;
    SOC_SET(SOC_PLL_SYS_BASE + 0x04) = PLL_PWR_PD | PLL_PWR_VCOPD | PLL_PWR_POSTDIVPD;
    SOC_SET(SOC_PLL_USB_BASE + 0x04) = PLL_PWR_PD | PLL_PWR_VCOPD | PLL_PWR_POSTDIVPD;
    ROSC_CTRL = (ROSC_CTRL & 0xFFFul) | ROSC_CTRL_DISABLE;
    TICKS_TIMER0_CTRL = 0;
    TIMER_INTR(SOC_TIMER0_BASE) = 0xFul;
    SCS_NVIC_ICPR(0) = 0xFul;                           /* TIMER0's four alarm lines, 0..3 */

    /* Asleep on the LPOSC until the alarm; on the ring oscillator on return. */
    sleepAtLposc();

    /* Awake: the alarm off, the crystal and the clocks as at boot, the time base and the
       tick forward by the sleep, the timer back on the crystal, the console back. */
    alarmOff();
    rtos_port_clocksRestore();
    t1 = timeRead();
    timerOnXosc();
    /* A second at a time: the tick's catch-up compares 32 bit microseconds as signed
       values (35 minutes at most in one step), and the ticks are counted one by one, so
       the section opens between the seconds for the interrupts and for the tasks the
       ticks made ready. A sleep of an hour is 3.6 million ticks at 1 kHz: the catch-up
       takes its time, the tasks run through it in the order of their wake-ups. */
    us = (t1 - t0) * 1000u;
    for(;;)
    {
        const uint32_t step = us > ADVANCE_STEP_US ? ADVANCE_STEP_US : (uint32_t)us;
        rtos_port_timeAdvance(step);
        if(us == (t1 - t0) * 1000u  &&  uart_usbRestart != NULL)
            uart_usbRestart();                          /* once, after the first step, before anything else runs */
        us -= step;
        if(us == 0)
            break;
        rtos_port_exitCritical(cs);
        cs = rtos_port_enterCritical();
    }
    rtos_port_exitCritical(cs);                         /* the switch the ticks asked for happens here */
    return (uint32_t)(t1 - t0);
}
#endif  /* LIGHT_SLEEP */

#else
typedef int power_arm_unused_t;
#endif  /* PORT_SOC_RP2350 */
