/**
 * @file soc_rp2350.c
 * The RP2350 under the Cortex-M port: clocks (crystal, PLL_SYS to F_CPU, the microsecond
 * tick generators), the resets of what the port and the HAL use, the kernel tick on
 * TIMER0 alarm 0, the run time and microsecond clock from the same counter, reset and
 * its cause through the watchdog and POWMAN, the watchdog itself, and the restart into
 * the ROM's BOOTSEL loader. Empty for any other SoC.
 */

#include "rtos.h"
#include "rtos_kernel.h"
#include "uart.h"

#if defined(PORT_SOC_RP2350)

/* The tick: TIMER0 alarm 0, read against the 64 bit microsecond counter all four alarms
   share; core 1 of an AMP pair (its own kernel) ticks on alarm 1 of the same timer. */
#if PORT_IS_AMP_CORE1
# define TICK_ALARM     1u
#else
# define TICK_ALARM     0u
#endif

/* Marks in watchdog scratch register 0: who asked for the reset (survives the reset).
   Registers 4..7 belong to the ROM: it reads them after a watchdog reset for a reboot
   request of its own (a jump address, a flash update, BOOTSEL), so a reset of ours
   clears them, or the ROM acts on whatever its last reboot left there. */
#define SCRATCH_SOFTWARE_RESET      0x5F72E5E7ul

#define RTOS_PORT_US_PER_TICK   (SOC_TIMER_HZ / RTOS_CFG_TICK_HZ)
#if SOC_TIMER_HZ % RTOS_CFG_TICK_HZ != 0
# error RTOS_CFG_TICK_HZ does not divide the microsecond timer exactly
#endif

static uint32_t _nextTick;
static uint32_t _tickInterrupts;
static uint32_t _wdtTimeoutMs;

/* PORT_CFG_BLACKBOX 1 (a bring-up build, nothing of it otherwise): progress marks and the
   fatal record go to the watchdog scratch registers, which survive a reset; the watchdog
   resets a board that hangs, and the next boot prints the previous run's record on the
   console and stops there. SCRATCH 1: the last mark (0xB0..0xBF) in the low byte and,
   above it, how many boots in a row died before the kernel started (three in a row and
   the board goes to BOOTSEL by itself, so a dead image needs no finger on the button);
   2: the cause and 3: the pc of a fatal exception (4..7 are the ROM's). A software reset
   asked for by the kernel (a panic) stops instead with the console served, so that the
   panic report and everything before it can be read. */
#ifndef PORT_CFG_BLACKBOX
# define PORT_CFG_BLACKBOX 0
#endif
#if PORT_CFG_BLACKBOX
static uint32_t _bb[8];
void rtos_port_bbMark(uint32_t m) { WATCHDOG_SCRATCH(1) = (WATCHDOG_SCRATCH(1) & 0xFF00ul) | m; }
void rtos_port_bbStore(uint8_t i, uint32_t v) { WATCHDOG_SCRATCH(i) = v; }
static void bbSnapshot(void)
{
    uint8_t i;
    uint32_t early = 0;
    for(i = 1; i < 3; ++i) { _bb[i] = WATCHDOG_SCRATCH(i); WATCHDOG_SCRATCH(i) = 0; }
    _bb[3] = WATCHDOG_SCRATCH(3);                   /* the boot counter _start keeps */
    (void)early;
    WATCHDOG_SCRATCH(1) = 0xB0ul;
    rtos_port_wdtStart(4000);
}
static void bbPutHex(uint32_t v)
{
    uint8_t i;
    uart_puts("0x");
    for(i = 0; i < 4; ++i) uart_putHex8((uint8_t)(v >> (24 - 8 * i)));
}
/** A previous run left a record: print it and stop, servicing the console. */
static void bbReport(void)
{
    uint8_t i;
    static const char * const names[] = { "mark", "cause", "boots" };
    if((_bb[1] & 0xF0ul) != 0xB0ul  ||  ((_bb[1] & 0xFFul) == 0xB0ul  &&  _bb[2] == 0))
        return;                                 /* nothing from before, or a plain early death: run */
    SOC_CLR(SOC_WATCHDOG_BASE + 0x00) = WATCHDOG_CTRL_ENABLE;
    uart_puts("\r\nBLACKBOX previous run:");
    for(i = 1; i < 4; ++i) { uart_putc(' '); uart_puts(names[i - 1]); uart_putc('='); bbPutHex(_bb[i]); }
    uart_puts("\r\n");
    rtos_port_halt();
}
#endif


/* ---- clocks and early setup ---------------------------------------------------------- */

static void resetBlocks(uint32_t bits)
{
    SOC_SET(RESETS_RESET) = bits;
    SOC_CLR(RESETS_RESET) = bits;
    while((RESETS_RESET_DONE & bits) != bits)
        ;
}

/** XOSC on, clk_ref on it, PLL_SYS to F_CPU, clk_sys and clk_peri on the PLL (or on the
    crystal with CPU_MHZ=12), the microsecond ticks of the timers and the watchdog. */
#if PORT_CFG_BLACKBOX
void rtos_port_bbMark(uint32_t m);
# define CLK_MARK(m)    rtos_port_bbMark(m)
/* A record of the clock registers at 0x20078000 (SRAM nobody uses, kept through the
   watchdog and BOOTSEL reboots) for the reader image: magic, then 20 words. */
# define BB_RECORD      ((volatile uint32_t *)0x20078000ul)
static void bbClockRecord(uint32_t tag)
{
    volatile uint32_t *r = BB_RECORD;
    r[0] = 0xC10C0000ul | tag;
    r[1] = XOSC_CTRL;             r[2] = XOSC_STATUS;           r[3] = XOSC_STARTUP;
    r[4] = CLK_REF_CTRL;          r[5] = CLK_REF_SELECTED;      r[6] = CLK_SYS_CTRL;        r[7] = CLK_SYS_SELECTED;
    r[8] = PLL_SYS_CS;            r[9] = PLL_SYS_PWR;           r[10] = PLL_SYS_FBDIV_INT;  r[11] = PLL_SYS_PRIM;
    r[12] = PLL_CS(SOC_PLL_USB_BASE); r[13] = PLL_PWR(SOC_PLL_USB_BASE); r[14] = PLL_FBDIV_INT(SOC_PLL_USB_BASE);
    r[15] = PORT_REG(RESETS_RESET); r[16] = RESETS_RESET_DONE;  r[17] = PORT_REG(SOC_POWMAN_BASE + 0x00);  /* BADPASSWD/..: POWMAN_STATE at 0x00? recorded raw */
    r[18] = PORT_REG(0x400e8000ul + 0x00); /* ROSC_CTRL */      r[19] = PORT_REG(0x400e8000ul + 0x18); /* ROSC_STATUS */
    r[20] = CLK_USB_CTRL;
}
#else
# define CLK_MARK(m)    ((void)0)
# define bbClockRecord(tag) ((void)0)
#endif

/** Start a PLL on the crystal: reset, REFDIV 1, FBDIV, power up, wait for the lock. The
    lock takes tens of microseconds once the crystal oscillates; a crystal that is still
    starting gives no lock at all, and a PLL started on a dead reference does not recover
    by itself, so the wait is bounded and the PLL is reset and started again, for up to
    about half a second of ROSC time. Returns true when locked. */
static bool pllStart(uint32_t base, uint32_t resetBit, uint32_t fbdiv, uint32_t pd1, uint32_t pd2)
{
    uint32_t attempt;
    for(attempt = 0; attempt < 25u; ++attempt)
    {
        uint32_t n;
        resetBlocks(resetBit);
        PLL_CS(base) = 1;                               /* REFDIV 1 */
        PLL_FBDIV_INT(base) = fbdiv;
        SOC_CLR(base + 0x04) = PLL_PWR_PD | PLL_PWR_VCOPD;
        for(n = 0; n < 40000ul  &&  (PLL_CS(base) & PLL_CS_LOCK) == 0; ++n)
            ;                                           /* about 20 ms at the ROSC's 6..12 MHz */
        if(PLL_CS(base) & PLL_CS_LOCK)
        {
            PLL_PRIM(base) = (pd1 << PLL_PRIM_POSTDIV1_LSB) | (pd2 << PLL_PRIM_POSTDIV2_LSB);
            SOC_CLR(base + 0x04) = PLL_PWR_POSTDIVPD;
            return true;
        }
    }
    return false;
}

bool rtos_port_pllStart(uint32_t base, uint32_t resetBit, uint32_t fbdiv, uint32_t pd1, uint32_t pd2)
{
    return pllStart(base, resetBit, fbdiv, pd1, pd2);
}

/** A tick generator at one microsecond: stopped first, "before changing the cycle count,
    always stop the tick generator" (datasheet 8.5.1). The second bring-up, after a light
    sleep (hal/arm/power.c), writes a running generator: without the stop it kept its state
    but stopped ticking, and TIMER0 and the watchdog with it (measured 2026-12-10). */
static void tickStart(volatile uint32_t *pCtrl, volatile uint32_t *pCycles)
{
    *pCtrl = 0;
    *pCycles = SOC_XOSC_HZ / 1000000ul;
    *pCtrl = TICKS_CTRL_ENABLE;
    while((*pCtrl & TICKS_CTRL_RUNNING) == 0)
        ;
}

static void clockInit(void)
{
    /* The crystal: FREQ_RANGE, the startup counter (about a millisecond at 12 MHz, as
       the SDK's default), enable, wait for the counter. The counter says nothing about the
       oscillation itself: a crystal that the ROM shut down a few milliseconds ago (its
       reboot after a UF2 write, measured 2026-12-08) takes far longer to come back than
       one that was never stopped, so nothing below trusts the crystal until PLL_SYS has
       locked on it: the glitchless mux to a clock that is not running never completes. */
    CLK_MARK(0x61);
    XOSC_STARTUP = (SOC_XOSC_HZ / 1000ul + 128ul) / 256ul;
    XOSC_CTRL = XOSC_CTRL_FREQ_1_15MHZ | XOSC_CTRL_ENABLE;
    while((XOSC_STATUS & XOSC_STATUS_STABLE) == 0)
        ;
    CLK_MARK(0x62);

    /* clk_sys on clk_ref (the ROSC, both running) while the PLL is set up. */
    CLK_SYS_CTRL = (CLK_SYS_CTRL & ~1ul) | CLK_SYS_SRC_CLK_REF;
    while((CLK_SYS_SELECTED & (1ul << CLK_SYS_SRC_CLK_REF)) == 0)
        ;
    CLK_MARK(0x63);

#if F_CPU != 12000000UL
    /* PLL_SYS: 12 MHz * FBDIV / POSTDIV1 / POSTDIV2, VCO within 750..1600 MHz. 150 MHz is
       1500 / 5 / 2; the other rated clocks of the table below the same way. */
# if F_CPU == 150000000UL
    enum { FBDIV = 125, PD1 = 5, PD2 = 2 };
# elif F_CPU == 125000000UL
    enum { FBDIV = 125, PD1 = 6, PD2 = 2 };
# elif F_CPU == 100000000UL
    enum { FBDIV = 100, PD1 = 6, PD2 = 2 };
# elif F_CPU == 48000000UL
    enum { FBDIV = 120, PD1 = 6, PD2 = 5 };
# else
#  error "CPU_MHZ: 150, 125, 100, 48 (PLL) or 12 (crystal)"
# endif
    if(!pllStart(SOC_PLL_SYS_BASE, RESET_PLL_SYS, FBDIV, PD1, PD2))
    {
        /* No lock within half a second: no crystal. Stay on the ROSC (6..12 MHz, F_CPU
           wrong) rather than hang; the black box records the clock registers. */
        CLK_MARK(0x6E);
        bbClockRecord(1);
        goto peripherals;
    }
    CLK_MARK(0x66);
#else
    {   /* no PLL to prove the crystal with: give it time, about 50 ms of ROSC */
        volatile uint32_t n;
        for(n = 0; n < 100000ul; ++n)
            ;
    }
#endif

    /* The crystal runs: clk_ref onto it, then clk_sys onto the PLL. */
    CLK_REF_CTRL = (CLK_REF_CTRL & ~3ul) | CLK_REF_SRC_XOSC;
    while((CLK_REF_SELECTED & (1ul << CLK_REF_SRC_XOSC)) == 0)
        ;
    CLK_REF_DIV = 1ul << CLK_DIV_INT_LSB;
    CLK_MARK(0x64);
#if F_CPU != 12000000UL
    CLK_SYS_DIV = 1ul << CLK_DIV_INT_LSB;
    CLK_SYS_CTRL = (CLK_SYS_CTRL & ~(0x7ul << 5)) | CLK_SYS_AUXSRC_PLL_SYS;
    CLK_SYS_CTRL = (CLK_SYS_CTRL & ~1ul) | CLK_SYS_SRC_AUX;
    while((CLK_SYS_SELECTED & (1ul << CLK_SYS_SRC_AUX)) == 0)
        ;
    CLK_MARK(0x67);
peripherals:
#endif
    /* clk_peri (the UARTs) follows clk_sys. */
    CLK_PERI_DIV = 1ul << CLK_DIV_INT_LSB;
    CLK_PERI_CTRL = CLK_CTRL_ENABLE | CLK_PERI_AUXSRC_CLK_SYS;

    /* One microsecond ticks from clk_ref (12 MHz) for the timers and the watchdog. */
    tickStart(&TICKS_TIMER0_CTRL, &TICKS_TIMER0_CYCLES);
    tickStart(&TICKS_TIMER1_CTRL, &TICKS_TIMER1_CYCLES);
    tickStart(&TICKS_WATCHDOG_CTRL, &TICKS_WATCHDOG_CYCLES);
}

#if PORT_IS_AMP_CORE1
void rtos_port_earlyInit(void)
{
    /* Core 1 of an AMP pair: core 0 has set up the clocks and the blocks, and the
       watchdog is its; only this core's own (rtos_port_coreInit). */
    (void)clockInit;
    rtos_port_coreInit();
}
#else
void rtos_port_earlyInit(void)
{
#if !PORT_CFG_BLACKBOX
    /* The watchdog may be running from before the reset: off until the application
       asks; its reason register is read by rtos_port_getResetCause later. (A black box
       build armed it in _start and keeps it.) Not on a try-before-you-buy boot of an OTA
       build: the ROM armed it for 16.7 s and the image must buy itself (hal/ota.h,
       ota_confirm) or be rolled back by it. */
# ifdef PORT_OTA_SLOTS
    if(rtos_port_imageDef[1] & PICOBIN_IMAGE_TBYB)
    {
        /* A trial image: the watchdog armed for its longest, 16.7 s, resetting the whole
           switched core (as the ROM describes its own try-before-you-buy watchdog, which
           was not found running on the board, 2026-12-10). ota_confirm turns it off once
           the image is bought; an image that hangs or never confirms is rebooted, and the
           ROM then prefers the other partition. */
        PSM_WDSEL = PSM_WDSEL_ALL & ~(PSM_WDSEL_ROSC | PSM_WDSEL_XOSC);
        WATCHDOG_LOAD = WATCHDOG_LOAD_MAX;
        WATCHDOG_CTRL = WATCHDOG_CTRL_ENABLE | WATCHDOG_CTRL_PAUSE_DBG0 | WATCHDOG_CTRL_PAUSE_DBG1 | WATCHDOG_CTRL_PAUSE_JTAG;
    }
    else
# endif
        SOC_CLR(SOC_WATCHDOG_BASE + 0x00) = WATCHDOG_CTRL_ENABLE;
#endif
#if PORT_CFG_BLACKBOX
    rtos_port_bbMark(0xA6);
#endif
    clockInit();
#if PORT_CFG_BLACKBOX
    rtos_port_bbMark(0xA7);
#endif
    resetBlocks(RESET_IO_BANK0 | RESET_PADS_BANK0 | RESET_UART0 | RESET_TIMER0 | RESET_TIMER1);
#if PORT_CFG_BLACKBOX
    rtos_port_bbMark(0xA8);
#endif
    rtos_port_coreInit();
#if PORT_CFG_BLACKBOX
    bbSnapshot();
#endif
}
#endif  /* PORT_IS_AMP_CORE1 */

void rtos_port_coreInit(void)
{
#if RTOS_CFG_SMP
    rtos_port_smpVectors();                     /* this core's VTOR on the table with the SMP switch */
#endif
    /* Exception priorities (port_regs.h): SVC above the mask, SysTick at the kernel
       level, PendSV last. Faults at 0, each on its own handler rather than escalated. */
    SCS_SHPR2 = (uint32_t)PORT_PRIO_SVC << 24;
    SCS_SHPR3 = ((uint32_t)PORT_PRIO_PENDSV << 16) | ((uint32_t)PORT_PRIO_KERNEL << 24);
    SCS_SHCSR |= SHCSR_MEMFAULTENA | SHCSR_BUSFAULTENA | SHCSR_USGFAULTENA | SHCSR_SECUREFAULTENA;

    /* The cycle counter for rtos_port_ccount and the HAL's delays. */
    SCS_DEMCR |= DEMCR_TRCENA;
    DWT_CYCCNT = 0;
    DWT_CTRL |= DWT_CTRL_CYCCNTENA;

#if RTOS_CFG_STACK_GUARD
    /* The MPU for the stack guard: region 0 is armed per switch (port.h), everything else
       is the default map for privileged code. Attribute 0: normal memory, non-cacheable. */
    SCS_MPU_MAIR0 = 0x44;
    SCS_MPU_RNR = 0;
    SCS_MPU_RLAR = 0;
    SCS_MPU_CTRL = MPU_CTRL_ENABLE | MPU_CTRL_PRIVDEFENA;
    __asm__ __volatile__ ("dsb\n\tisb" : : : "memory");
#endif
}

#if RTOS_CFG_SMP || PORT_IS_AMP_CORE0
/** Core 1 out of its wait in the ROM (datasheet 5.3, as pico-sdk's multicore_launch_core1):
    held off and let go through the PSM first, then the six word handshake over the SIO
    FIFO, each word echoed back, from the start again on a mismatch; a 0 drains the FIFO
    and wakes the other core (SEV) first. */
void soc_launchCore1(uint32_t vtor, uint32_t sp, uint32_t pc);
void soc_launchCore1(uint32_t vtor, uint32_t sp, uint32_t pc)
{
    const uint32_t seq[6] = { 0, 0, 1, vtor, sp, pc };
    uint32_t i = 0;

    SOC_SET(SOC_PSM_BASE + 0x04) = PSM_PROC1;              /* FRCE_OFF: core 1 into reset */
    while((PSM_FRCE_OFF & PSM_PROC1) == 0)
        ;
    SOC_CLR(SOC_PSM_BASE + 0x04) = PSM_PROC1;              /* and out: back in the ROM's wait loop */
    while(i < 6)
    {
        const uint32_t cmd = seq[i];
        uint32_t response;
        if(cmd == 0)
        {
            while(SIO_FIFO_ST & SIO_FIFO_ST_VLD)            /* drain what core 1 sent */
                (void)SIO_FIFO_RD;
            __asm__ __volatile__ ("sev" : : : "memory");
        }
        while((SIO_FIFO_ST & SIO_FIFO_ST_RDY) == 0)
            ;
        SIO_FIFO_WR = cmd;
        __asm__ __volatile__ ("sev" : : : "memory");
        while((SIO_FIFO_ST & SIO_FIFO_ST_VLD) == 0)
            __asm__ __volatile__ ("wfe" : : : "memory");
        response = SIO_FIFO_RD;
        i = response == cmd ? i + 1u : 0u;
    }
}
#endif


/* ---- tick and time ------------------------------------------------------------------- */

/** Count every tick whose boundary has passed and arm the alarm for the next one. The
    alarm fires on equality with the low word, so a period that has already gone by (a long
    critical section, a flash write, a tickless sleep) is counted here and the alarm is never
    left behind the counter. Also the catch-up after a tickless sleep: a tick already counted
    there is not counted again when the alarm's interrupt is then taken. */
static void countTicks(void)
{
    do
    {
        while((int32_t)(TIMER_TIMERAWL(SOC_TIMER0_BASE) - _nextTick) >= 0)
        {
            _nextTick += RTOS_PORT_US_PER_TICK;
            rtos_tickFromIsr();
        }
        TIMER_ALARM(SOC_TIMER0_BASE, TICK_ALARM) = _nextTick;
        /* The alarm fires on equality only: a boundary that passed between the count and
           the arming would wait 71 minutes, so once more in that case (an alarm that did
           fire meanwhile finds nothing to count in its interrupt). */
    }
    while((int32_t)(TIMER_TIMERAWL(SOC_TIMER0_BASE) - _nextTick) >= 0);
}

static void tickIsr(void)
{
    ++ _tickInterrupts;
#if PORT_CFG_BLACKBOX
    if(_tickInterrupts == 1) rtos_port_bbMark(0xB2);
#endif
    TIMER_INTR(SOC_TIMER0_BASE) = 1ul << TICK_ALARM;   /* acknowledge the tick alarm */
    countTicks();
}

#if RTOS_CFG_TICKLESS
void rtos_port_idleSleepTicks(rtos_tick_t ticks)
{
    const rtos_port_cs_t cs = rtos_port_enterCritical();
    uint32_t n;
    uint32_t zero = 0, lvl = PORT_BASEPRI_CRITICAL;
#if RTOS_CFG_SMP
    /* Under the lock now: the deadline again (another core may have added one since the
       idle loop read it), and past the next tick only while the other cores are idle
       (rtos_kernel.h: only this core counts ticks). */
    ticks = rtos_kernel_ticksToNextWake();
    if(!rtos_kernel_tickSleepAllowed())
        ticks = 1;
#endif
    n = ticks == RTOS_FOREVER ? 1000ul : (uint32_t)ticks;

    /* Never past half the watchdog timeout, never more than 1000 ticks (the catch-up
       compares 32 bit differences as signed values). */
    if(_wdtTimeoutMs != 0  &&  n > _wdtTimeoutMs * RTOS_CFG_TICK_HZ / 2000ul)
        n = (uint32_t)(_wdtTimeoutMs * RTOS_CFG_TICK_HZ / 2000ul);
    if(n > 1000ul)
        n = 1000ul;
    if(n > 1)
        TIMER_ALARM(SOC_TIMER0_BASE, TICK_ALARM) = _nextTick + (n - 1u) * RTOS_PORT_US_PER_TICK;

    /* wfi wakes only for an interrupt that would preempt with PRIMASK clear: one that
       BASEPRI masks does not wake it. So the sleep is held closed by PRIMASK with BASEPRI
       at 0, wfi wakes on any pending interrupt, and the section is restored (BASEPRI
       first, then PRIMASK off) before the ticks that passed are counted and the handler
       of the interrupt that woke us runs (rtos_tickFromIsr once each, porting.md's rule). */
#if RTOS_CFG_SMP
    /* The lock is let go for the sleep (held, the other core would spin on it until this
       one woke); PRIMASK, set first, keeps the window to wfi closed. Another core that
       leaves idle meanwhile rings the bell and waits for the count below. */
    rtos_kernel_tickSleeping = n > 1;
    __asm__ __volatile__ ("cpsid i" : : : "memory");
    rtos_port_lockRelease();
#endif
    __asm__ __volatile__ ("cpsid i\n\tmsr basepri, %0\n\tdsb\n\twfi\n\tisb\n\tmsr basepri, %1\n\tcpsie i"
                          : : "r"(zero), "r"(lvl) : "memory");
#if RTOS_CFG_SMP
    rtos_port_lockAcquire();
#endif
    countTicks();
#if RTOS_CFG_SMP
    rtos_kernel_tickSleeping = 0;
#endif
    rtos_kernel_isrTailInline();                /* a caught up tick may have readied a task */
    rtos_port_exitCritical(cs);
}
#endif

uint32_t rtos_port_tickInterrupts(void)
{
    return _tickInterrupts;
}

void rtos_port_clocksRestore(void)
{
    clockInit();
}

void rtos_port_timeAdvance(uint32_t us)
{
    const uint32_t lo = TIMER_TIMERAWL(SOC_TIMER0_BASE), hi = TIMER_TIMERAWH(SOC_TIMER0_BASE);
    const uint64_t t = (((uint64_t)hi << 32) | lo) + us;
    TIMER_TIMELW(SOC_TIMER0_BASE) = (uint32_t)t;            /* latched, applied with the high word */
    TIMER_TIMEHW(SOC_TIMER0_BASE) = (uint32_t)(t >> 32);
    countTicks();                               /* the ticks of the sleep, one by one */
    rtos_kernel_isrTailInline();                /* as after a tickless sleep: a switch, if one is due, at the section's end */
}

void rtos_port_startTimer(void)
{
#if PORT_CFG_BLACKBOX
    bbReport();                                 /* the console is up by now: a record stops here */
    rtos_port_bbMark(0xB1);
#endif
    _nextTick = TIMER_TIMERAWL(SOC_TIMER0_BASE) + RTOS_PORT_US_PER_TICK;
    SOC_SET(SOC_TIMER0_BASE + 0x40) = 1ul << TICK_ALARM;    /* INTE, atomic: core 1 of an AMP pair enables its own */
    rtos_port_attachInterrupt(IRQ_TIMER0_ALARM(TICK_ALARM), tickIsr);
    TIMER_ALARM(SOC_TIMER0_BASE, TICK_ALARM) = _nextTick;
}

uint32_t rtos_getTimeUs(void)
{
    return TIMER_TIMERAWL(SOC_TIMER0_BASE);
}


/* ---- reset, watchdog ----------------------------------------------------------------- */

static void watchdogReset(void) __attribute__((noreturn));
static void watchdogReset(void)
{
    WATCHDOG_SCRATCH(4) = 0;                    /* no reboot request for the ROM: a plain boot */
    WATCHDOG_SCRATCH(5) = 0;
    WATCHDOG_SCRATCH(6) = 0;
    WATCHDOG_SCRATCH(7) = 0;
    PSM_WDSEL = PSM_WDSEL_ALL & ~(PSM_WDSEL_ROSC | PSM_WDSEL_XOSC);
    WATCHDOG_CTRL = WATCHDOG_CTRL_TRIGGER;
    for(;;)
        ;
}

/** The ROM's reboot(flags, delay_ms, p0, p1) through its table lookup (datasheet 5.4),
    with no return; back here only if the ROM said no. */
static void romReboot(uint32_t flags, uint32_t p0)
{
    typedef uintptr_t (*lookupFn_t)(uint32_t code, uint32_t mask);
    typedef int (*rebootFn_t)(uint32_t flags, uint32_t delayMs, uint32_t p0, uint32_t p1);
    uintptr_t addr = SOC_ROM_BASE + 0x16;
    lookupFn_t lookup;
    rebootFn_t reboot;

    __asm__ __volatile__ ("" : "+r"(addr));        /* the ROM is at 0: not a null object to the compiler */
    lookup = (lookupFn_t)(uintptr_t)*(const volatile uint16_t *)addr;
    reboot = (rebootFn_t)lookup(ROM_FUNC_REBOOT, ROM_FLAG_FUNC_ARM_SEC);
    if(reboot != NULL)
        reboot(flags | ROM_REBOOT_NO_RETURN, 10, p0, 0);
}

#ifdef PORT_OTA_SLOTS
static uint32_t _flashUpdateAddr;               /* hal/arm/ota.c: the next reset boots this partition */
void rtos_port_rebootFlashUpdateAt(uint32_t flashAddr)
{
    _flashUpdateAddr = flashAddr;
}
#endif

void rtos_port_reset(void)
{
#ifdef PORT_OTA_SLOTS
    if(_flashUpdateAddr != 0)
    {
        /* An update was written (hal/arm/ota.c): the ROM's flash update boot tries that
           partition first, under its try-before-you-buy watchdog. */
        (void)rtos_port_enterCritical();
        romReboot(ROM_REBOOT_FLASH_UPDATE, _flashUpdateAddr);
        watchdogReset();                        /* the ROM said no: a plain reset at least */
    }
#endif
#if PORT_CFG_BLACKBOX
    /* A bring-up build: the kernel asked for a reset (a panic, most likely): stop here
       with the console served, so the report and the lines before it can be read. */
    SOC_CLR(SOC_WATCHDOG_BASE + 0x00) = WATCHDOG_CTRL_ENABLE;
    rtos_port_halt();
#else
    WATCHDOG_SCRATCH(0) = SCRATCH_SOFTWARE_RESET;
    watchdogReset();
#endif
}

/** POWMAN's HAD_* flags stay set from the power-on through every later reset (measured
    2026-12-08: HAD_POR still set four watchdog resets later), so the watchdog's reason
    register is read first: it is zero only after a hardware reset. A watchdog reset with
    our marker in scratch 0 is a software reset; one with the ROM's own data in scratch
    4..7 is the ROM's (BOOTSEL, a UF2 written, the loader's reboot) and counts as an
    external reset, as pressing a reset button would; the rest is the watchdog timeout.
    Called once, by rtos_init, which keeps the answer. */
uint8_t rtos_port_getResetCause(void)
{
    const uint32_t chip = POWMAN_CHIP_RESET;
    const uint32_t wdt = WATCHDOG_REASON;

    if(wdt & (WATCHDOG_REASON_TIMER | WATCHDOG_REASON_FORCE))
    {
        if(WATCHDOG_SCRATCH(0) == SCRATCH_SOFTWARE_RESET)
        {
            WATCHDOG_SCRATCH(0) = 0;
            return RTOS_RESET_SOFTWARE;
        }
        if(WATCHDOG_SCRATCH(7) == 0xB007C0D3ul  ||  WATCHDOG_SCRATCH(5) != 0  ||  WATCHDOG_SCRATCH(6) != 0)
            return RTOS_RESET_EXTERNAL;
        return RTOS_RESET_WATCHDOG;
    }
    if((chip & POWMAN_HAD_SWCORE_PD)  &&  (POWMAN_SCRATCH(7) & 0xFFFFul) == SCRATCH_DEEP_SLEEP)
    {
        POWMAN_SCRATCH(7) = POWMAN_PASSWORD;    /* the marker power_deepSleep left: read once */
        return RTOS_RESET_DEEP_SLEEP;
    }
    if(chip & POWMAN_HAD_BOR)
        return RTOS_RESET_BROWN_OUT;
    if(chip & POWMAN_HAD_RUN_LOW)
        return RTOS_RESET_EXTERNAL;
    if(chip & POWMAN_HAD_POR)
        return RTOS_RESET_POWER_ON;
    return RTOS_RESET_UNKNOWN;
}

void rtos_port_wdtStart(uint32_t timeoutMs)
{
    uint32_t us = timeoutMs * 1000ul;
    if(timeoutMs > WATCHDOG_LOAD_MAX / 1000ul)
        us = WATCHDOG_LOAD_MAX;
    _wdtTimeoutMs = timeoutMs;
    WATCHDOG_SCRATCH(4) = 0;                    /* as in watchdogReset: a timeout boots plainly */
    WATCHDOG_SCRATCH(5) = 0;
    WATCHDOG_SCRATCH(6) = 0;
    WATCHDOG_SCRATCH(7) = 0;
    PSM_WDSEL = PSM_WDSEL_ALL & ~(PSM_WDSEL_ROSC | PSM_WDSEL_XOSC);
    WATCHDOG_LOAD = us;
    WATCHDOG_CTRL = WATCHDOG_CTRL_ENABLE | WATCHDOG_CTRL_PAUSE_DBG0 | WATCHDOG_CTRL_PAUSE_DBG1 | WATCHDOG_CTRL_PAUSE_JTAG;
}

void rtos_port_wdtKick(void)
{
    uint32_t us = _wdtTimeoutMs * 1000ul;
    if(_wdtTimeoutMs > WATCHDOG_LOAD_MAX / 1000ul)
        us = WATCHDOG_LOAD_MAX;
    WATCHDOG_LOAD = us;
}

/** The ROM's reboot(flags, delay_ms, p0, p1) through its table lookup (datasheet 5.4):
    BOOTSEL with no return, so the USB drive appears without a finger on the button. */
void rtos_port_resetToBootloader(void)
{
    (void)rtos_port_enterCritical();
    romReboot(ROM_REBOOT_BOOTSEL, 0);
    watchdogReset();                            /* the ROM said no: a plain reset at least */
}

#else
typedef int soc_rp2350_unused_t;
#endif  /* PORT_SOC_RP2350 */
