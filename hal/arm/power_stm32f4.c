/**
 * @file power_stm32f4.c
 * Sleep on the STM32F4 (hal/power.h) with the RTC (RM0368 17) as the clock that keeps time
 * through both sleeps and wakes the chip: its calendar counts on the 32.768 kHz crystal
 * (LSE) in the backup domain, which no reset and no sleep stops, and its wake-up timer
 * ends the sleep through EXTI line 22.
 *
 * The RTC clock: the LSE, started at the first use (2.2 s from a cold board, measured
 * 2026-12-11; it keeps running afterwards for as long as the board has power), or the
 * internal LSI (about 32 kHz, +-50 % by the datasheet) when no crystal starts within
 * 5 s, or when built with -DPOWER_CFG_LSI=1; the LSI is then measured against TIM5 (the
 * crystal's microseconds) by timer 5's channel 4, which the chip can connect to it (TIM5_OR
 * TI4_RMP), over 2048 of its cycles (64 ms). The calendar runs at 1 Hz from prescalers 8
 * and f / 8 (4096 for the crystal), so its sub-second register counts in steps of 244 us;
 * power_timeMs() is the calendar in milliseconds since 2000-01-01; a new backup domain's
 * calendar is set to 2001-01-01 (the year 00 would read as never set, RTC_ISR INITS).
 * The calendar is read from its counters (BYPSHAD), not from the shadow registers, which
 * lag after a Stop. One task starts the RTC (rtcStart); a task that waits for the crystal
 * does so with rtos_delay, so the others run, and every wait there has a limit.
 *
 * Light sleep (power_lightSleep): Stop mode with the low power regulator: every clock of
 * the core domain stopped (HSE, PLL, HSI), RAM and registers kept; the processor waits in
 * wfi for the wake-up timer (the RTC divided by 16, 2048 Hz, up to 32 s; a longer sleep in
 * legs of up to 18 hours on its 1 Hz clock and a last one on the fast clock, the calendar
 * read between them, so no sleep is cut short and every one ends to the millisecond).
 * Woken, the chip runs on the HSI: the port's clock bring-up puts the crystal
 * and the PLL back (rtos_port_clocksRestore), TIM5, which stood still with its bus clock,
 * is moved forward by what the calendar counted and the ticks of it are counted
 * (rtos_port_timeAdvance, a second at a time with the critical section opened between
 * the seconds: a long sleep's ticks are many), the USB console is attached afresh (uart_usbRestart: 150 ms of
 * detachment, the host enumerates it again). The tick's compare is off for the sleep, its
 * interrupt would end it at once. The independent watchdog keeps counting in Stop (the
 * LSI keeps running): an application that sleeps longer than its timeout is reset.
 *
 * Deep sleep (power_deepSleep): Standby: everything off but the backup domain, left by
 * the wake-up timer for sleeps up to 32 s and by the RTC's alarm A (day of the month, time
 * and sub-second) for longer ones, up to 28 days (POWER_DEEP_SLEEP_MAX_MS); the
 * wake-up is a reset, PWR_CSR's SBF tells it apart (rtos_port_getResetCause:
 * RTOS_RESET_DEEP_SLEEP). The F401 has no backup SRAM: POWER_RTC_DATA is a section of
 * SRAM (port/arm/stm32f401.ld, 80 bytes at most) copied into the RTC's 20 backup registers
 * before the sleep and back by the boot out of Standby (the port's reset cause, before
 * main; the linker script holds the section to the registers' 80 bytes). One core: the F401 has one.
 */

#include "rtos.h"
#include "rtos_assert.h"
#include "uart.h"
#include "power.h"

#if defined(PORT_SOC_STM32F4) && !defined(PORT_SOC_STM32F4_QEMU)

#define LSE_HZ          32768ul
#define LSE_WAIT_US     5000000ul
#define PREDIV_A        8u                  /* the asynchronous prescaler, as a divisor */
#define CAL_FRACT       19                  /* power_slowClockPeriod: Q13.19 microseconds */
#define LSI_CYCLES      2048u               /* measured over 256 captures of 8 cycles */
#define WUT_DIV16_MAX_MS 32000ul
#define WUT_MAX_COUNTS  65536ul
#define LSI_NOMINAL_HZ  32000ul
#define LSI_WAIT_US     100000ul            /* for one capture of 8 cycles (250 us), or for LSIRDY */
#define ADVANCE_STEP_US 1000000ul           /* the tick's catch-up after a sleep, per critical section */

void uart_usbRestart(void) __attribute__((weak));   /* hal/arm/usb_hw_dwc2.h; absent with USART1 */

extern uint32_t _power_data_start[], _power_data_end[];

static uint32_t _rtcHz;                     /* 0 until the RTC is running */
static uint8_t _rtcStarting;                /* a task is in rtcStart */

/** A wait of rtcStart, which may take seconds (the crystal): a task lets the others run
    meanwhile; before rtos_start() there is nobody to let run. */
static void pause(void)
{
    if(rtos_getCurrentTask() != RTOS_IDLE_TASK)
        rtos_delay(RTOS_MS(10));
}

/* ---- the RTC ------------------------------------------------------------------------- */

static void rtcUnlock(void)  { RTC_WPR = 0xCAu; RTC_WPR = 0x53u; }
static void rtcLock(void)    { RTC_WPR = 0xFFu; }

/** The LSI's frequency against TIM5's microseconds: channel 4 captures on every 8th LSI
    edge, 256 captures timed. */
static uint32_t lsiMeasure(void)
{
    uint32_t c0 = 0, c1, i, t0 = soc_nowUs();
    bool ok = true;
    RCC_CSR |= RCC_CSR_LSION;
    while((RCC_CSR & RCC_CSR_LSIRDY) == 0)
        if((uint32_t)(soc_nowUs() - t0) > LSI_WAIT_US)
            return LSI_NOMINAL_HZ;                      /* not seen on a chip: the nominal rate rather than a hang */
    TIM5_OR = 1ul << 6;                                 /* TI4_RMP 01: the LSI */
    TIM_CCMR2(SOC_TIM5_BASE) = (TIM_CCMR2(SOC_TIM5_BASE) & ~(0xFFul << 8)) | (1ul << 8) | (3ul << 10);  /* CC4S input TI4, IC4PSC /8 */
    TIM_CCER(SOC_TIM5_BASE) |= 1ul << 12;               /* CC4E */
    for(i = 0; i <= LSI_CYCLES / 8u  &&  ok; ++i)
    {
        TIM_SR(SOC_TIM5_BASE) = ~TIM_SR_CC4IF;
        t0 = soc_nowUs();
        while((TIM_SR(SOC_TIM5_BASE) & TIM_SR_CC4IF) == 0  &&  ok)
            ok = (uint32_t)(soc_nowUs() - t0) <= LSI_WAIT_US;
        if(i == 0)
            c0 = TIM_CCR4(SOC_TIM5_BASE);
    }
    c1 = TIM_CCR4(SOC_TIM5_BASE);
    TIM_CCER(SOC_TIM5_BASE) &= ~(1ul << 12);
    TIM5_OR = 0;
    if(!ok  ||  c1 == c0)
        return LSI_NOMINAL_HZ;
    return (uint32_t)(((uint64_t)LSI_CYCLES * 1000000ull + (c1 - c0) / 2u) / (c1 - c0));
}

/** The crystal oscillator on and ready, or off again when it does not start in time. A
    task waits with rtos_delay: the 2.2 s of a cold crystal are the other tasks' to use. */
static bool lseStart(void)
{
    const uint32_t t0 = soc_nowUs();
    RCC_BDCR |= RCC_BDCR_LSEON;
    while((RCC_BDCR & RCC_BDCR_LSERDY) == 0)
    {
        if((uint32_t)(soc_nowUs() - t0) > LSE_WAIT_US)
        {
            RCC_BDCR &= ~RCC_BDCR_LSEON;                /* the oscillator without a crystal is not left driving */
            return false;
        }
        pause();
    }
    return true;
}

/** The RTC running and its frequency known: the LSE (or the LSI) selected and enabled once
    for the backup domain's life, the calendar set to 2001-01-01 when it never was. The
    calendar keeps running through resets and both sleeps. */
static void rtcStart(void)
{
    uint32_t want = RCC_BDCR_RTCSEL_LSE, hz = LSE_HZ;
    /* One task starts the RTC, which takes seconds with a cold crystal; one that comes
       meanwhile waits for it (a task: before rtos_start() nobody else is here). The claim
       is the only critical section. */
    for(;;)
    {
        rtos_port_cs_t cs;
        bool taken;
        if(_rtcHz != 0)
            return;
        cs = rtos_port_enterCritical();
        taken = _rtcStarting;
        _rtcStarting = 1;
        rtos_port_exitCritical(cs);
        if(!taken)
            break;
        pause();
    }
    RCC_APB1ENR |= RCC_APB1_PWR;
    (void)RCC_APB1ENR;
    PWR_CR |= PWR_CR_DBP;

#if defined(POWER_CFG_LSI) && POWER_CFG_LSI
    want = RCC_BDCR_RTCSEL_LSI;
#else
    if(!lseStart())
        want = RCC_BDCR_RTCSEL_LSI;                     /* no crystal: the LSI, measured */
#endif

    /* The source is chosen once per backup domain: a domain that has another one takes
       its reset (the backup registers and the calendar go with it, and the crystal
       oscillator, which is started again). A new domain has none and needs no reset. */
    if((RCC_BDCR & RCC_BDCR_RTCSEL_MASK) != want)
    {
        if((RCC_BDCR & RCC_BDCR_RTCSEL_MASK) != 0)
        {
            RCC_BDCR |= RCC_BDCR_BDRST;
            RCC_BDCR &= ~RCC_BDCR_BDRST;
            if(want == RCC_BDCR_RTCSEL_LSE  &&  !lseStart())
                want = RCC_BDCR_RTCSEL_LSI;
        }
        RCC_BDCR |= want;
    }
    if(want == RCC_BDCR_RTCSEL_LSI)
        hz = lsiMeasure();
    RCC_BDCR |= RCC_BDCR_RTCEN;

    /* A new calendar (a new backup domain, or one never set): the prescalers for 1 Hz and
       2001-01-01 00:00:00. A running one is left alone: the initialisation mode stops it
       and starts the second over, which loses up to a second at every boot; the LSI's
       prescalers stay as first measured (its drift goes into the calendar), the wake-up
       counts use this boot's measurement, timeRead the prescaler in the register. */
    if((RTC_ISR & RTC_ISR_INITS) == 0)
    {
        const uint32_t prediv = ((PREDIV_A - 1u) << 16) | (hz / PREDIV_A - 1u);
        rtcUnlock();
        RTC_ISR = RTC_ISR_INIT;
        while((RTC_ISR & RTC_ISR_INITF) == 0)
            ;
        RTC_PRER = prediv & 0x7FFFul;                   /* the synchronous divider first, then both */
        RTC_PRER = prediv;
        RTC_TR = 0;
        RTC_DR = 0x012101ul;                            /* 2001-01-01: a year 00 would leave INITS clear and look unset at every boot */
        RTC_ISR = 0;                                    /* INIT off: the calendar runs */
        rtcLock();
    }
    rtcUnlock();
    RTC_CR |= RTC_CR_BYPSHAD;                           /* calRead */
    rtcLock();
    _rtcHz = hz;
    _rtcStarting = 0;
}

static uint32_t bcd(uint32_t v)
{
    return (v >> 4) * 10u + (v & 0xFu);
}

/** Days from 2000-01-01 to a date of 2000..2099. */
static uint32_t daysSince2000(uint32_t y, uint32_t m, uint32_t d)
{
    static const uint16_t before[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    uint32_t days = y * 365u + (y + 3u) / 4u + before[m - 1u] + d - 1u;
    if(m > 2u  &&  (y % 4u) == 0)
        ++ days;
    return days;
}

/** The calendar as numbers, and (timeRead) in milliseconds since 2000-01-01. */
typedef struct { uint32_t y, m, d, secs, ms, presc; } cal_t;

static void calRead(cal_t *c)
{
    uint32_t ssr, tr, dr;
    /* The counters themselves (BYPSHAD, rtcStart), read until two reads agree: the shadow
       registers hold the time before a Stop for a while after it, also once RSF has been
       cleared and has come back (seen on the board 2026-12-14: a read right after the
       wake-up gave the time the sleep began). */
    do
    {
        ssr = RTC_SSR;
        tr = RTC_TR;
        dr = RTC_DR;
    }
    while(ssr != RTC_SSR  ||  tr != RTC_TR  ||  dr != RTC_DR);
    c->presc = RTC_PRER & 0x7FFFul;
    c->y = bcd((dr >> 16) & 0xFFu); c->m = bcd((dr >> 8) & 0x1Fu); c->d = bcd(dr & 0x3Fu);
    c->secs = bcd((tr >> 16) & 0x3Fu) * 3600u + bcd((tr >> 8) & 0x7Fu) * 60u + bcd(tr & 0x7Fu);
    c->ms = (c->presc - (ssr & 0xFFFFul)) * 1000u / (c->presc + 1u);
}

static uint64_t timeRead(void)
{
    cal_t c;
    calRead(&c);
    return ((uint64_t)daysSince2000(c.y, c.m, c.d) * 86400u + c.secs) * 1000u + c.ms;
}

/** Both wake-up sources off and their flags cleared, the RTC unlocked: a flag left set
    with its interrupt enabled would end the next Standby at once. */
static void wakeSourcesOff(void)
{
    RTC_CR &= ~(RTC_CR_WUTE | RTC_CR_WUTIE | RTC_CR_ALRAE | RTC_CR_ALRAIE);
    RTC_ISR_CLEAR(RTC_ISR_WUTF | RTC_ISR_ALRAF);
}

/** The wake-up timer for @p ms or for a part of it, never for more: off, its counter
    written, the flag, the EXTI line and the interrupt's pending bit cleared, on with its
    interrupt (the EXTI line's rising edge is what leaves Stop). Up to 32 s on the RTC
    clock divided by 16, to half a millisecond. Beyond that on the calendar's 1 Hz, whose
    first count comes within a second and not after one: a second less than asked, and at
    most the counter's 65536; the caller reads the calendar and comes again for the rest. */
static void wakeupIn(uint32_t ms)
{
    uint32_t counts, sel;
    if(ms <= WUT_DIV16_MAX_MS)
    {
        counts = (uint32_t)(((uint64_t)ms * _rtcHz + 8000u) / 16000u);
        sel = RTC_CR_WUCKSEL_DIV16;
    }
    else
    {
        counts = ms / 1000u - 1u;
        sel = RTC_CR_WUCKSEL_SPRE;
    }
    if(counts == 0)
        counts = 1;
    if(counts > WUT_MAX_COUNTS)
        counts = WUT_MAX_COUNTS;
    rtcUnlock();
    wakeSourcesOff();
    while((RTC_ISR & RTC_ISR_WUTWF) == 0)
        ;
    RTC_WUTR = counts - 1u;
    RTC_CR = (RTC_CR & ~RTC_CR_WUCKSEL_MASK) | sel;
    RTC_ISR_CLEAR(RTC_ISR_WUTF);
    RTC_CR |= RTC_CR_WUTE | RTC_CR_WUTIE;
    rtcLock();
    EXTI_IMR |= EXTI_LINE_RTC_WKUP;
    EXTI_RTSR |= EXTI_LINE_RTC_WKUP;
    EXTI_PR = EXTI_LINE_RTC_WKUP;
    SCS_NVIC_ICPR(IRQ_RTC_WKUP / 32u) = 1ul << (IRQ_RTC_WKUP % 32u);    /* of the leg before: wfi would not wait */
}

static uint32_t toBcd(uint32_t v)
{
    return ((v / 10u) << 4) | (v % 10u);
}

/** Alarm A at the calendar's time plus @p ms, for the Standby the wake-up timer's 18 hours
    do not reach: the day of the month, the time and the sub-second (4 ms steps) compared,
    so the alarm is the first such moment, which is the one meant for up to 28 days
    (POWER_DEEP_SLEEP_MAX_MS). Standby is left by the alarm's flag itself, no EXTI line. */
static void alarmIn(uint32_t ms)
{
    static const uint8_t daysIn[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    cal_t c;
    uint64_t t;
    uint32_t secs, ss;
    calRead(&c);
    t = (uint64_t)c.secs * 1000u + c.ms + ms;           /* milliseconds from this day's midnight */
    c.d += (uint32_t)(t / 86400000ul);
    t %= 86400000ul;
    for(;;)
    {
        const uint32_t n = daysIn[c.m - 1u] + ((c.m == 2u  &&  (c.y % 4u) == 0) ? 1u : 0u);
        if(c.d <= n)
            break;
        c.d -= n;
        if(++c.m > 12u) { c.m = 1; ++c.y; }
    }
    secs = (uint32_t)t / 1000u;
    ss = c.presc - ((uint32_t)t % 1000u) * (c.presc + 1u) / 1000u;     /* the sub-second register counts down */
    rtcUnlock();
    wakeSourcesOff();
    while((RTC_ISR & RTC_ISR_ALRAWF) == 0)
        ;
    RTC_ALRMAR = (toBcd(c.d) << 24) | (toBcd(secs / 3600u) << 16) | (toBcd(secs / 60u % 60u) << 8) | toBcd(secs % 60u);
    RTC_ALRMASSR = (15ul << 24) | ss;                   /* all 15 bits of the sub-second compared */
    RTC_ISR_CLEAR(RTC_ISR_ALRAF);
    RTC_CR |= RTC_CR_ALRAE | RTC_CR_ALRAIE;
    rtcLock();
}

static void wakeupOff(void)
{
    rtcUnlock();
    RTC_CR &= ~(RTC_CR_WUTE | RTC_CR_WUTIE);
    RTC_ISR_CLEAR(RTC_ISR_WUTF);
    rtcLock();
    EXTI_PR = EXTI_LINE_RTC_WKUP;
    SCS_NVIC_ICPR(IRQ_RTC_WKUP / 32u) = 1ul << (IRQ_RTC_WKUP % 32u);
}

/** The wake-up's interrupt: only has to be taken (power_lightSleep clears the flags). */
static void wakeupIsr(void)
{
    wakeupOff();
}

/* ---- hal/power.h --------------------------------------------------------------------- */

uint64_t power_timeMs(void)
{
    rtos_port_cs_t cs;
    uint64_t t;
    rtcStart();
    cs = rtos_port_enterCritical();
    t = timeRead();
    rtos_port_exitCritical(cs);
    return t;
}

uint32_t power_slowClockPeriod(void)
{
    rtcStart();
    return (uint32_t)(((1000000ull << CAL_FRACT) + _rtcHz / 2u) / _rtcHz);
}

void power_deepSleep(uint32_t ms)
{
    uint32_t *p = _power_data_start, i = 0;
    /* Longer than the alarm can tell apart: a fault of the application, said aloud, and
       the longest sleep there is when the checks are built out. */
    RTOS_CHECK(ms <= POWER_DEEP_SLEEP_MAX_MS, ms, POWER_DEEP_SLEEP_MAX_MS);
    if(ms > POWER_DEEP_SLEEP_MAX_MS)
        ms = POWER_DEEP_SLEEP_MAX_MS;
    rtcStart();
    uart_flush();
    (void)rtos_port_enterCritical();                    /* nothing runs after this */
    while(p < _power_data_end  &&  i < RTC_BKP_COUNT)
        RTC_BKPR(i++) = *p++;
    if(ms <= WUT_DIV16_MAX_MS)
        wakeupIn(ms);                                   /* to half a millisecond */
    else
        alarmIn(ms);
    PWR_CR |= PWR_CR_CWUF | PWR_CR_CSBF;
    PWR_CR |= PWR_CR_PDDS;
    SCS_SCR |= SCR_SLEEPDEEP;
    for(;;)
        __asm__ __volatile__ ("dsb\n\twfi" : : : "memory");     /* Standby from here */
}

uint32_t power_lightSleep(uint32_t ms)
{
    static bool attached;
    rtos_port_cs_t cs;
    uint64_t t0, t1, us;
    uint32_t zero = 0, lvl = PORT_BASEPRI_CRITICAL;

    rtcStart();
    uart_flush();
    cs = rtos_port_enterCritical();
    if(!attached)
    {
        rtos_port_attachInterrupt(IRQ_RTC_WKUP, wakeupIsr);
        attached = true;
    }
    t0 = t1 = timeRead();
    rtos_port_tickPause(true);
    PWR_CR = (PWR_CR & ~PWR_CR_PDDS) | PWR_CR_LPDS;
    SCS_SCR |= SCR_SLEEPDEEP;
    /* In legs of the wake-up timer until the calendar says the time is up: one leg up to
       32 s, longer sleeps in legs of up to 18 hours on the 1 Hz clock and a last short one
       on the fast clock, so the end is as exact as a short sleep's. Between the legs the
       chip is awake on the HSI for the calendar's read, a millisecond. */
    while(t1 - t0 < ms)
    {
        wakeupIn(ms - (uint32_t)(t1 - t0));
    /* wfi wakes only for an interrupt that would preempt with PRIMASK clear, not for one
       BASEPRI masks (the wake-up's is at the kernel level): PRIMASK holds the section
       closed and BASEPRI goes to 0 for the wait, as in the idle sleep. Until the wake-up
       flag is set: anything else that ends the Stop is slept through again. */
        while((RTC_ISR & RTC_ISR_WUTF) == 0)
            __asm__ __volatile__ ("cpsid i\n\tmsr basepri, %0\n\tdsb\n\twfi\n\tisb\n\tmsr basepri, %1\n\tcpsie i"
                                  : : "r"(zero), "r"(lvl) : "memory");
        t1 = timeRead();
    }
    SCS_SCR &= ~SCR_SLEEPDEEP;

    /* Awake on the HSI: the crystal and the PLL back, the time base and the tick forward
       by the sleep, the console back. */
    rtos_port_clocksRestore();
    wakeupOff();
    t1 = timeRead();
    rtos_port_tickPause(false);
    /* The time base and the tick forward by the sleep, a second at a time: the tick's
       catch-up compares 32 bit microseconds as signed values (35 minutes at most in one
       step), and the ticks are counted one by one, so the section opens between the
       seconds for the interrupts and for the tasks the ticks made ready. A sleep of an
       hour is 3.6 million ticks at 1 kHz: the catch-up takes its time, the tasks run
       through it in the order of their wake-ups. */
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

#else
typedef int power_stm32f4_unused_t;
#endif  /* PORT_SOC_STM32F4 */
