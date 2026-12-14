/**
 * @file soc_stm32f4.c
 * The STM32F401 under the Cortex-M port: clocks (HSE crystal, PLL to 84 MHz and the USB's
 * 48 MHz), the kernel tick as a compare on TIM5's free running microsecond count, the run
 * time and microsecond clock from the same counter, reset and its cause through RCC_CSR,
 * the independent watchdog, and the restart into the ROM's DFU loader. Empty for any
 * other SoC.
 *
 * PORT_SOC_STM32F4_QEMU (BOARD=netduinoplus2, QEMU's STM32F405 model) changes what the
 * model lacks: no clock bring-up (no RCC: its registers read zero and the waits would
 * never end), the reset cause from a mark the port leaves before its own resets (as on
 * QEMU's MPS2), no DWT. The model's TIM2..5 count correctly but have no compare
 * interrupts, and QEMU 8.2's update interrupt is armed at "now" plus an absolute time
 * (stm32f2xx_timer.c, timer_mod in set_alarm), so it comes later the longer the machine
 * runs: SysTick is the only timer interrupt to rely on. It is run as a one shot alarm to
 * the earliest of three events, all in TIM5's microseconds: the next tick (or the end of
 * a tickless sleep), the application timer's next period (whose interrupt is TIM2's NVIC
 * line, set pending by hand, so that it stays a source of its own) and the watchdog's
 * deadline (no IWDG either).
 */

#include "rtos.h"
#include "rtos_kernel.h"
#include "uart.h"

#if defined(PORT_SOC_STM32F4)

#define RTOS_PORT_US_PER_TICK   (SOC_TIMER_HZ / RTOS_CFG_TICK_HZ)
#if SOC_TIMER_HZ % RTOS_CFG_TICK_HZ != 0
# error RTOS_CFG_TICK_HZ does not divide the microsecond timer exactly
#endif
#if F_CPU != SOC_SYSCLK_HZ
# error "the STM32F4 port's F_CPU must be SOC_SYSCLK_HZ (soc_stm32f4.h)"
#endif

/* Marks in a word that survives a reset (SRAM keeps its contents through every reset but
   a power-on): a reset to the ROM's loader asked for by rtos_port_resetToBootloader. */
#define MARK_TO_LOADER      0xDF0B007Ful
#define MARK_SOFTWARE       0x50F7B007ul    /* QEMU: rtos_port_reset */
#define MARK_WATCHDOG       0x3D0B007Ful    /* QEMU: the TIM4 watchdog */
static uint32_t _resetMark __attribute__((section(".noinit")));

static uint32_t _nextTick;
static uint32_t _tickInterrupts;
static uint32_t _wdtTimeoutMs;
static uint32_t _runHi, _runLast;           /* the 32 bit microsecond count extended to 64 */
static uint8_t _cause;


/* ---- early setup --------------------------------------------------------------------- */

/** To the ROM's system memory loader (RM0368 2.4, AN2606 "STM32F401xB/C"): the chip as
    the reset left it (HSI, nothing enabled but SYSCFG), the system memory mapped at 0,
    MSP and PC from its vector table. Thread mode back on MSP with no mask, as after a
    reset. The loader enumerates as DFU on the USB (0483:df11). */
#if !defined(PORT_SOC_STM32F4_QEMU)
static void jumpToLoader(void) __attribute__((noreturn));
static void jumpToLoader(void)
{
    const uint32_t sp = *(const volatile uint32_t *)SOC_SYSMEM_BASE;
    const uint32_t pc = *(const volatile uint32_t *)(SOC_SYSMEM_BASE + 4u);

    RCC_APB2ENR |= RCC_APB2_SYSCFG;
    (void)RCC_APB2ENR;
    SYSCFG_MEMRMP = 1u;                         /* MEM_MODE 01: system flash at 0 */
    SCS_VTOR = 0;
    __asm__ __volatile__ (
        "msr basepri, %2\n\t"
        "msr control, %2\n\t"                   /* privileged, MSP in thread mode */
        "isb\n\t"
        "msr msp, %0\n\t"
        "bx %1"
        : : "r"(sp), "r"(pc), "r"(0u) : "memory");
    for(;;)
        ;
}
#endif

static void usbDetach(void);

static inline __attribute__((always_inline)) void clockInit(void)
{
    /* The crystal, then the flash's wait states for 84 MHz at 3.3 V (RM0368 3.4.1, table
       6: 2 WS above 64 MHz) with prefetch and both ART caches, before the clock rises. */
    RCC_CR |= RCC_CR_HSEON;
    while((RCC_CR & RCC_CR_HSERDY) == 0)
        ;
    FLASH_ACR = FLASH_ACR_LATENCY(2) | FLASH_ACR_PRFTEN | FLASH_ACR_ICEN | FLASH_ACR_DCEN;
    while((FLASH_ACR & FLASH_ACR_LATENCY_MASK) != FLASH_ACR_LATENCY(2))
        ;

    /* The PLL off while it is configured (it is after a reset; after a light sleep too). */
    RCC_CFGR = (RCC_CFGR & ~RCC_CFGR_SW_MASK) | RCC_CFGR_SW_HSI;
    while((RCC_CFGR & RCC_CFGR_SWS_MASK) != 0)
        ;
    RCC_CR &= ~RCC_CR_PLLON;
    while(RCC_CR & RCC_CR_PLLRDY)
        ;
    /* VCO = 25 MHz / 25 * 336 = 336 MHz; SYSCLK = VCO / 4 = 84 MHz; USB = VCO / 7 = 48 MHz.
       The reserved bits keep their reset values (RM0368 6.3.2). */
    RCC_PLLCFGR = (RCC_PLLCFGR & ~(0x3Ful | (0x1FFul << 6) | (3ul << 16) | RCC_PLLCFGR_SRC_HSE | (0xFul << 24)))
                | RCC_PLLCFGR_M(25) | RCC_PLLCFGR_N(336) | RCC_PLLCFGR_P(4) | RCC_PLLCFGR_SRC_HSE | RCC_PLLCFGR_Q(7);
    RCC_CFGR = (RCC_CFGR & ~(0xFul << 4) & ~(7ul << 10) & ~(7ul << 13)) | RCC_CFGR_PPRE1_DIV2;   /* AHB /1, APB1 /2, APB2 /1 */
    RCC_CR |= RCC_CR_PLLON;
    while((RCC_CR & RCC_CR_PLLRDY) == 0)
        ;
    RCC_CFGR = (RCC_CFGR & ~RCC_CFGR_SW_MASK) | RCC_CFGR_SW_PLL;
    while((RCC_CFGR & RCC_CFGR_SWS_MASK) != RCC_CFGR_SWS_PLL)
        ;
}

/** The reset cause from RCC_CSR (RM0368 6.3.21), read once and the flags cleared, so the
    next reset reports itself alone. The NRST pin flag is set by every reset (the chip
    drives its own pin), so it counts only when nothing else is set; a power-on sets the
    brown-out flag too. */
#if defined(PORT_SOC_STM32F4_QEMU)
/** The model has no RCC_CSR: the cause is the mark the port left before its reset
    (software or the TIM4 watchdog), anything else a power-on. */
static uint8_t readResetCause(void)
{
    return _resetMark == MARK_SOFTWARE ? RTOS_RESET_SOFTWARE
           : _resetMark == MARK_WATCHDOG ? RTOS_RESET_WATCHDOG : RTOS_RESET_POWER_ON;
}
#else
extern uint32_t _power_data_start[], _power_data_end[];  /* POWER_RTC_DATA, stm32f401.ld */

static uint8_t readResetCause(void)
{
    const uint32_t csr = RCC_CSR;
    RCC_CSR |= RCC_CSR_RMVF;
    /* Out of Standby (power_deepSleep, hal/arm/power_stm32f4.c): PWR's flag, not RCC's;
       POWER_RTC_DATA back from the RTC's backup registers it was copied into (an empty
       section when the image has none: no word is copied). */
    RCC_APB1ENR |= RCC_APB1_PWR;
    (void)RCC_APB1ENR;
    if(PWR_CSR & PWR_CSR_SBF)
    {
        uint32_t *p = _power_data_start;
        volatile uint32_t *bkp = &RTC_BKPR(0);
        PWR_CR |= PWR_CR_CSBF | PWR_CR_CWUF;
        while(p < _power_data_end)
            *p++ = *bkp++;
        return RTOS_RESET_DEEP_SLEEP;
    }
    if(csr & (RCC_CSR_IWDGRSTF | RCC_CSR_WWDGRSTF))
        return RTOS_RESET_WATCHDOG;
    if(csr & RCC_CSR_SFTRSTF)
        return RTOS_RESET_SOFTWARE;
    if(csr & RCC_CSR_PORRSTF)
        return RTOS_RESET_POWER_ON;
    if(csr & RCC_CSR_BORRSTF)
        return RTOS_RESET_BROWN_OUT;
    if(csr & RCC_CSR_PINRSTF)
        return RTOS_RESET_EXTERNAL;
    return RTOS_RESET_UNKNOWN;
}
#endif

void rtos_port_earlyInit(void)
{
#if defined(PORT_SOC_STM32F4_QEMU)
    _cause = readResetCause();
    _resetMark = 0;
#else
    if(_resetMark == MARK_TO_LOADER)
    {
        _resetMark = 0;
        jumpToLoader();
    }
    _resetMark = 0;
    _cause = readResetCause();

    clockInit();

    /* Started by the ROM's DFU loader (":leave" after an upload), which jumps here without
       a reset: its USB device still on the bus with the host holding its address, its
       clocks set up. The sign is SYSCFG_MEMRMP, which only a reset sets from the BOOT
       pins: running from the flash with the system memory still mapped at 0 (the BOOT0
       pin at power-on, or jumpToLoader) means no reset came between. The OTG core's
       clock on is the other sign (no reset leaves it on). Off the bus for long enough,
       with the core's clock on so that the disconnect reaches it, and a real reset, so
       that every boot starts from the reset state and the host enumerates afresh. */
    RCC_APB2ENR |= RCC_APB2_SYSCFG;
    (void)RCC_APB2ENR;
    if((SYSCFG_MEMRMP & 3u) != 0  ||  (RCC_AHB2ENR & RCC_AHB2_OTGFS))
    {
        RCC_AHB2ENR |= RCC_AHB2_OTGFS;          /* the sign usbDetach looks for */
        RCC_AHB1ENR |= RCC_AHB1_GPIOA;
        (void)RCC_AHB1ENR;
        RCC_APB1ENR |= RCC_APB1_TIM5;
        (void)RCC_APB1ENR;
        TIM_CR1(SOC_TIM5_BASE) = 0;
        TIM_PSC(SOC_TIM5_BASE) = SOC_TIMCLK_HZ / SOC_TIMER_HZ - 1u;
        TIM_ARR(SOC_TIM5_BASE) = 0xFFFFFFFFul;
        TIM_EGR(SOC_TIM5_BASE) = TIM_EGR_UG;
        TIM_CR1(SOC_TIM5_BASE) = TIM_CR1_CEN;
        rtos_port_reset();
    }
#endif

    /* The blocks the port and the HAL use: the GPIO ports of the board, TIM5 (time base,
       tick) and TIM2 (application timer) on APB1, USART1 on APB2. */
    RCC_AHB1ENR |= RCC_AHB1_GPIOA | RCC_AHB1_GPIOB | RCC_AHB1_GPIOC;
    RCC_APB1ENR |= RCC_APB1_TIM2 | RCC_APB1_TIM5 | RCC_APB1_PWR;
    RCC_APB2ENR |= RCC_APB2_SYSCFG;
    (void)RCC_APB2ENR;                          /* the enable takes two cycles to land (RM0368 6.3.x note) */

    /* The time base: TIM5 counting microseconds over its full 32 bits; the prescaler is
       loaded by the update event. */
    TIM_CR1(SOC_TIM5_BASE) = 0;
    TIM_PSC(SOC_TIM5_BASE) = SOC_TIMCLK_HZ / SOC_TIMER_HZ - 1u;
    TIM_ARR(SOC_TIM5_BASE) = 0xFFFFFFFFul;
    TIM_EGR(SOC_TIM5_BASE) = TIM_EGR_UG;
    TIM_SR(SOC_TIM5_BASE) = 0;
    TIM_CR1(SOC_TIM5_BASE) = TIM_CR1_CEN;

    rtos_port_coreInit();
}

void rtos_port_coreInit(void)
{
    /* Exception priorities (port_regs.h): SVC above the mask, SysTick at the kernel
       level, PendSV last. Faults at 0, each on its own handler rather than escalated
       (Armv7-M has no SecureFault). */
    SCS_SHPR2 = (uint32_t)PORT_PRIO_SVC << 24;
    SCS_SHPR3 = ((uint32_t)PORT_PRIO_PENDSV << 16) | ((uint32_t)PORT_PRIO_KERNEL << 24);
    SCS_SHCSR |= SHCSR_MEMFAULTENA | SHCSR_BUSFAULTENA | SHCSR_USGFAULTENA;

#if !defined(PORT_SOC_STM32F4_QEMU)
    /* The cycle counter for rtos_port_ccount and the tests (QEMU has no DWT). */
    SCS_DEMCR |= DEMCR_TRCENA;
    DWT_CYCCNT = 0;
    DWT_CTRL |= DWT_CTRL_CYCCNTENA;
#endif

#if RTOS_CFG_STACK_GUARD
    /* The MPU for the stack guard: region 0 is armed per switch (port.h), everything else
       is the default map for privileged code. */
    SCS_MPU_RNR = 0;
    SCS_MPU_RASR = 0;
    SCS_MPU_CTRL = MPU_CTRL_ENABLE | MPU_CTRL_PRIVDEFENA;
    __asm__ __volatile__ ("dsb\n\tisb" : : : "memory");
#endif
}


/* ---- tick and time ------------------------------------------------------------------- */

uint64_t soc_runTimeCounter(void)
{
    /* Interrupts masked by the caller; called at every switch and every tick, far more
       often than the 71 minutes the 32 bit count takes to wrap. */
    const uint32_t now = TIM_CNT(SOC_TIM5_BASE);
    if(now < _runLast)
        ++ _runHi;
    _runLast = now;
    return ((uint64_t)_runHi << 32) | now;
}

uint32_t rtos_getTimeUs(void)
{
    return TIM_CNT(SOC_TIM5_BASE);
}

/** Count every tick whose boundary has passed and arm the compare for the next one. The
    compare fires on equality, so a boundary that passed between the count and the arming
    would wait a full wrap: once more in that case (a compare that did fire meanwhile finds
    nothing to count in its interrupt). Also the catch-up after a tickless sleep. */
static inline __attribute__((always_inline)) void countTicks(void)
{
    do
    {
        while((int32_t)(TIM_CNT(SOC_TIM5_BASE) - _nextTick) >= 0)
        {
            _nextTick += RTOS_PORT_US_PER_TICK;
            rtos_tickFromIsr();
        }
        TIM_CCR1(SOC_TIM5_BASE) = _nextTick;
    }
    while((int32_t)(TIM_CNT(SOC_TIM5_BASE) - _nextTick) >= 0);
}

#if defined(PORT_SOC_STM32F4_QEMU)
/* ---- QEMU: SysTick as a one shot alarm to the next event ------------------------------- */

static uint32_t _sleepUntil;                /* a tickless sleep's end, 0: none */
static uint32_t _appNext, _appPeriod;       /* the application timer, period 0: off */
static uint32_t _wdtDeadline;               /* 0: off */

/** SysTick to the earliest event: at least a microsecond ahead, at most its 24 bits. */
static void alarmRearm(void)
{
    const uint32_t now = TIM_CNT(SOC_TIM5_BASE);
    uint32_t next = _sleepUntil != 0 ? _sleepUntil : _nextTick, us, cycles;
    if(_appPeriod != 0  &&  (int32_t)(_appNext - next) < 0)
        next = _appNext;
    if(_wdtDeadline != 0  &&  (int32_t)(_wdtDeadline - next) < 0)
        next = _wdtDeadline;
    us = (int32_t)(next - now) > 0 ? next - now : 1u;
    cycles = us > 0xFFFFFFul / (F_CPU / 1000000ul) ? 0xFFFFFFul : us * (F_CPU / 1000000ul);
    SCS_SYST_RVR = cycles - 1u;
    SCS_SYST_CVR = 0;                           /* the count starts again from the new value */
}

static void wdtBite(void) __attribute__((noreturn));
static void wdtBite(void)
{
    _resetMark = MARK_WATCHDOG;
    __asm__ __volatile__ ("dsb" : : : "memory");
    SCS_AIRCR = (0x05FAul << 16) | (1ul << 2);
    for(;;)
        ;
}

static void tickIsr(void)
{
    const uint32_t now = TIM_CNT(SOC_TIM5_BASE);
    ++ _tickInterrupts;
    if(_wdtDeadline != 0  &&  (int32_t)(now - _wdtDeadline) >= 0)
        wdtBite();
    if(_appPeriod != 0  &&  (int32_t)(now - _appNext) >= 0)
    {
        do
            _appNext += _appPeriod;
        while((int32_t)(now - _appNext) >= 0);
        SCS_NVIC_ISPR(IRQ_TIM2 / 32u) = 1ul << (IRQ_TIM2 % 32u);   /* the application timer's own line */
    }
    (void)soc_runTimeCounter();
    countTicks();
    alarmRearm();
}

void soc_qemuAppTimer(uint32_t periodUs)
{
    const rtos_port_cs_t cs = rtos_port_enterCritical();
    _appPeriod = periodUs;
    _appNext = TIM_CNT(SOC_TIM5_BASE) + periodUs;
    rtos_port_attachSysTick(tickIsr);
    alarmRearm();                               /* the reload first: SysTick on with 0 stops QEMU's timer */
    SCS_SYST_CSR = SYST_CSR_CLKSOURCE | SYST_CSR_TICKINT | SYST_CSR_ENABLE;   /* before rtos_start, too */
    rtos_port_exitCritical(cs);
}

uint32_t soc_qemuAppElapsed(void)
{
    return TIM_CNT(SOC_TIM5_BASE) - (_appNext - _appPeriod);
}

void soc_qemuAppPeriod(uint32_t periodUs)
{
    _appPeriod = periodUs;                      /* from the next period on, as a reload */
}
#else
static void tickIsr(void)
{
    ++ _tickInterrupts;
    TIM_SR(SOC_TIM5_BASE) = ~TIM_SR_CC1IF;      /* rc_w0: a 0 clears, the 1s leave the others */
    (void)soc_runTimeCounter();                 /* the 64 bit extension sees every wrap */
    countTicks();
}
#endif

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
#if defined(PORT_SOC_STM32F4_QEMU)
    if(n > 1)
    {
        _sleepUntil = _nextTick + (n - 1u) * RTOS_PORT_US_PER_TICK;
        alarmRearm();
    }
#else
    if(n > 1)
        TIM_CCR1(SOC_TIM5_BASE) = _nextTick + (n - 1u) * RTOS_PORT_US_PER_TICK;
#endif

    /* As on the RP2350: PRIMASK holds the sleep closed with BASEPRI at 0, so that wfi
       wakes for any pending interrupt; the mask is back before the ticks are counted and
       the waking interrupt's handler runs. */
    __asm__ __volatile__ ("cpsid i\n\tmsr basepri, %0\n\tdsb\n\twfi\n\tisb\n\tmsr basepri, %1\n\tcpsie i"
                          : : "r"(zero), "r"(lvl) : "memory");
    countTicks();
#if defined(PORT_SOC_STM32F4_QEMU)
    _sleepUntil = 0;
    alarmRearm();
#endif
    rtos_kernel_isrTailInline();                /* a caught up tick may have readied a task */
    rtos_port_exitCritical(cs);
}
#endif

uint32_t rtos_port_tickInterrupts(void)
{
    return _tickInterrupts;
}

#if !defined(PORT_SOC_STM32F4_QEMU)
void rtos_port_clocksRestore(void)
{
    clockInit();
}

/** After a Stop, in a critical section: TIM5 moved forward by the time it stood still,
    the ticks of it counted one by one, the kernel's tail run (a switch the ticks asked for
    happens when the section ends). */
void rtos_port_timeAdvance(uint32_t us)
{
    TIM_CNT(SOC_TIM5_BASE) = TIM_CNT(SOC_TIM5_BASE) + us;
    (void)soc_runTimeCounter();
    countTicks();
    TIM_SR(SOC_TIM5_BASE) = ~TIM_SR_CC1IF;
    rtos_kernel_isrTailInline();
}

/** The tick's compare off for a Stop (its pending interrupt would end the sleep at once)
    and on again. */
void rtos_port_tickPause(int paused)
{
    TIM_DIER(SOC_TIM5_BASE) = paused ? 0u : TIM_DIER_CC1IE;
    TIM_SR(SOC_TIM5_BASE) = ~TIM_SR_CC1IF;
    SCS_NVIC_ICPR(IRQ_TIM5 / 32u) = 1ul << (IRQ_TIM5 % 32u);
}
#endif  /* !PORT_SOC_STM32F4_QEMU */

/** The tick on TIM5's compare. The count starts again from 0 here, so that the time base
    and the tick count the same time: the start before the scheduler takes 175 ms with the
    USB console (the SE0 of soc_usbSe0, the core's 25 ms to device mode), which the
    microseconds would otherwise carry ahead of the ticks for good (tc01 holds them within
    0.5 percent). Every wait before this point measures an interval, not a time since boot. */
void rtos_port_startTimer(void)
{
    TIM_CNT(SOC_TIM5_BASE) = 0;
    _runLast = 0;
    _nextTick = RTOS_PORT_US_PER_TICK;
#if defined(PORT_SOC_STM32F4_QEMU)
    /* QEMU: the SysTick alarm; the ticks are counted against TIM5 (countTicks), so the
       two clocks cannot drift apart. An application timer started before keeps its phase
       in TIM5's count from 0. */
    _appNext = _appPeriod != 0 ? _appPeriod : 0u;
    rtos_port_attachSysTick(tickIsr);
    alarmRearm();
    SCS_SYST_CSR = SYST_CSR_CLKSOURCE | SYST_CSR_TICKINT | SYST_CSR_ENABLE;
#else
    TIM_CCR1(SOC_TIM5_BASE) = _nextTick;
    TIM_SR(SOC_TIM5_BASE) = ~TIM_SR_CC1IF;
    TIM_DIER(SOC_TIM5_BASE) = TIM_DIER_CC1IE;
    rtos_port_attachInterrupt(IRQ_TIM5, tickIsr);
#endif
}


/* ---- reset, watchdog ----------------------------------------------------------------- */

/** With the USB console up (the OTG core clocked), the device leaves the bus before the
    reset (soc_usbSe0): the reset alone lets go of no pull-up a resistor holds, and a short
    detachment is missed by the host, which then goes on talking to the old address of a
    device that no longer answers it. */
static void usbDetach(void)
{
    if(RCC_AHB2ENR & RCC_AHB2_OTGFS)
        soc_usbSe0();
}

void rtos_port_reset(void)
{
#if defined(PORT_SOC_STM32F4_QEMU)
    _resetMark = MARK_SOFTWARE;
#endif
    usbDetach();
    __asm__ __volatile__ ("dsb" : : : "memory");
    SCS_AIRCR = (0x05FAul << 16) | (1ul << 2);      /* VECTKEY, SYSRESETREQ */
    for(;;)
        ;
}

uint8_t rtos_port_getResetCause(void)
{
    return _cause;
}

#if defined(PORT_SOC_STM32F4_QEMU)
/** QEMU has no IWDG: a deadline in TIM5's microseconds that the SysTick alarm checks
    (wdtBite); a kick moves it. Interrupts masked for longer than the timeout are not
    caught, as they would be by the real watchdog. */
void rtos_port_wdtStart(uint32_t timeoutMs)
{
    const rtos_port_cs_t cs = rtos_port_enterCritical();
    _wdtTimeoutMs = timeoutMs;
    _wdtDeadline = (TIM_CNT(SOC_TIM5_BASE) + timeoutMs * 1000ul) | 1u;   /* never 0, which is off */
    alarmRearm();
    rtos_port_exitCritical(cs);
}

void rtos_port_wdtKick(void)
{
    _wdtDeadline = (TIM_CNT(SOC_TIM5_BASE) + _wdtTimeoutMs * 1000ul) | 1u;
}
#else
/** The independent watchdog on the LSI (about 32 kHz, RM0368 17.3): the smallest prescaler
    whose 12 bit reload covers the timeout. Once started it cannot be stopped; a reset of
    any kind stops it (unless the option bytes select the hardware watchdog). */
void rtos_port_wdtStart(uint32_t timeoutMs)
{
    uint32_t pr = 0, reload;
    for(;;)
    {
        reload = (uint32_t)((uint64_t)timeoutMs * IWDG_LSI_HZ / (1000ul * (4ul << pr)));
        if(reload <= 0xFFFu  ||  pr == 6u)
            break;
        ++ pr;
    }
    if(reload > 0xFFFu)
        reload = 0xFFFu;
    if(reload == 0u)
        reload = 1u;
    _wdtTimeoutMs = timeoutMs;
    IWDG_KR = IWDG_KEY_START;                   /* also starts the LSI */
    IWDG_KR = IWDG_KEY_UNLOCK;
    IWDG_PR = pr;
    IWDG_RLR = reload;
    while(IWDG_SR != 0)                         /* PVU, RVU: the values reach the LSI domain */
        ;
    IWDG_KR = IWDG_KEY_RELOAD;
}

void rtos_port_wdtKick(void)
{
    IWDG_KR = IWDG_KEY_RELOAD;
}
#endif

/** The ROM's DFU loader, so that `make upload` needs no buttons: a mark that survives the
    reset, and rtos_port_earlyInit jumps there before it touches the clocks. */
void rtos_port_resetToBootloader(void)
{
    (void)rtos_port_enterCritical();
#if !defined(PORT_SOC_STM32F4_QEMU)
    _resetMark = MARK_TO_LOADER;                /* QEMU: no loader, a plain reset */
#endif
    rtos_port_reset();
}

#else
typedef int soc_stm32f4_unused_t;
#endif  /* PORT_SOC_STM32F4 */
