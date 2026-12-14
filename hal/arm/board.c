/**
 * @file board.c
 * Board support of the Cortex-M boards: the application timer (TIMER1 alarm 0 on the Pico
 * 2 W, TIM2 channel 1 on the Black Pill F401) and the high resolution probe timer on
 * SysTick; the MPS2's CMSDK timer in QEMU.
 */

#include "rtos.h"
#include "board.h"

#if defined(PORT_SOC_RP2350) || (defined(PORT_SOC_STM32F4) && !defined(PORT_SOC_STM32F4_QEMU))

void board_appTimer_rtosBody(void);
void board_hiresTimer_rtosBody(void);

static uint32_t _appPeriodUs, _appLast;
static uint32_t _hiresReload;

#if defined(PORT_SOC_STM32F4)
/* TIM2 (32 bit) counting microseconds, channel 1 compare as the alarm. */
# define APP_NOW()          TIM_CNT(SOC_TIM2_BASE)
# define APP_ACK()          (TIM_SR(SOC_TIM2_BASE) = ~TIM_SR_CC1IF)
# define APP_ARM(t)         (TIM_CCR1(SOC_TIM2_BASE) = (t))
#else
/* TIMER1 alarm 0 against its microsecond counter. */
# define APP_NOW()          TIMER_TIMERAWL(SOC_TIMER1_BASE)
# define APP_ACK()          (TIMER_INTR(SOC_TIMER1_BASE) = 1ul << 0)
# define APP_ARM(t)         (TIMER_ALARM(SOC_TIMER1_BASE, 0) = (t))
#endif

static void appTimerIsr(void)
{
    /* The next alarm from the last one, not from now, so the rate holds; a period that
       has already passed (a long critical section) is skipped to the next one ahead. The
       alarm is written first and the time read after it: an alarm written for a time that
       has just passed would wait for the counter to wrap (71 minutes). The flag is cleared
       in the loop, so an alarm that fired between the write and the check is one of the
       skipped periods and not a second interrupt. */
    do
    {
        APP_ACK();
        _appLast += _appPeriodUs;
        APP_ARM(_appLast);
    }
    while((int32_t)(_appLast - APP_NOW()) <= 0);
    board_appTimer_rtosBody();
}

void board_appTimerStart(uint32_t hz)
{
    _appPeriodUs = BOARD_APP_TIMER_COUNT_HZ / hz;
#if defined(PORT_SOC_STM32F4)
    TIM_CR1(SOC_TIM2_BASE) = 0;
    TIM_PSC(SOC_TIM2_BASE) = SOC_TIMCLK_HZ / SOC_TIMER_HZ - 1u;
    TIM_ARR(SOC_TIM2_BASE) = 0xFFFFFFFFul;
    TIM_EGR(SOC_TIM2_BASE) = TIM_EGR_UG;            /* loads the prescaler */
    TIM_CR1(SOC_TIM2_BASE) = TIM_CR1_CEN;
    _appLast = APP_NOW() + _appPeriodUs;
    APP_ARM(_appLast);
    TIM_SR(SOC_TIM2_BASE) = 0;
    TIM_DIER(SOC_TIM2_BASE) = TIM_DIER_CC1IE;
    rtos_port_attachInterrupt(IRQ_TIM2, appTimerIsr);
#else
    _appLast = APP_NOW() + _appPeriodUs;
    TIMER_INTE(SOC_TIMER1_BASE) |= 1ul << 0;
    rtos_port_attachInterrupt(IRQ_TIMER1_ALARM(0), appTimerIsr);
    APP_ARM(_appLast);
#endif
}

uint32_t board_appTimerElapsed(void)
{
    return APP_NOW() - (_appLast - _appPeriodUs);
}

static void hiresIsr(void)
{
    board_hiresTimer_rtosBody();
}

void board_hiresTimerStart(uint32_t hz)
{
    _hiresReload = F_CPU / hz - 1ul;
    SCS_SYST_CSR = 0;
    SCS_SYST_RVR = _hiresReload;
    SCS_SYST_CVR = 0;
    rtos_port_attachSysTick(hiresIsr);
    SCS_SYST_CSR = SYST_CSR_ENABLE | SYST_CSR_TICKINT | SYST_CSR_CLKSOURCE;
}

/** Cycles since the interrupt: SysTick counts down from the reload value to 0. */
uint32_t board_hiresTimerElapsed(void)
{
    return _hiresReload - SCS_SYST_CVR;
}

void board_hiresTimerStop(void)
{
    SCS_SYST_CSR = 0;
}

/** The period of the next cycle (the reload is read when the counter wraps). */
void board_hiresTimerSetPeriod(uint32_t counts)
{
    _hiresReload = counts - 1ul;
    SCS_SYST_RVR = _hiresReload;
}

#elif defined(PORT_SOC_STM32F4_QEMU)

void board_appTimer_rtosBody(void);

/* QEMU's STM32F405 (BOARD=netduinoplus2): the model's timer interrupts are not usable
   (soc_stm32f4.c), so the period is kept by the port's SysTick alarm, which sets TIM2's
   NVIC line pending: the interrupt is still a line of its own, as on the board. */
static void appTimerIsr(void)
{
    board_appTimer_rtosBody();
}

void board_appTimerStart(uint32_t hz)
{
    rtos_port_attachInterrupt(IRQ_TIM2, appTimerIsr);
    soc_qemuAppTimer(BOARD_APP_TIMER_COUNT_HZ / hz);
}

uint32_t board_appTimerElapsed(void)
{
    return soc_qemuAppElapsed();
}

void board_hiresTimerSetPeriod(uint32_t counts)
{
    soc_qemuAppPeriod(counts);
}

#elif defined(PORT_SOC_MPS2)

void board_appTimer_rtosBody(void);
static uint32_t _appPeriod;

/* CMSDK TIMER1 reloads itself: the counts since the interrupt are the period minus the
   value; a new period (the probe) is the next reload. */
static void appTimerIsr(void)
{
    CMSDK_TIMER_INTSTATUS(SOC_TIMER1_BASE) = 1;
    board_appTimer_rtosBody();
}

void board_appTimerStart(uint32_t hz)
{
    _appPeriod = BOARD_APP_TIMER_COUNT_HZ / hz;
    CMSDK_TIMER_CTRL(SOC_TIMER1_BASE) = 0;
    CMSDK_TIMER_RELOAD(SOC_TIMER1_BASE) = _appPeriod;
    CMSDK_TIMER_VALUE(SOC_TIMER1_BASE) = _appPeriod;
    rtos_port_attachInterrupt(IRQ_TIMER1, appTimerIsr);
    CMSDK_TIMER_CTRL(SOC_TIMER1_BASE) = CMSDK_TIMER_CTRL_EN | CMSDK_TIMER_CTRL_IRQEN;
}

uint32_t board_appTimerElapsed(void)
{
    return CMSDK_TIMER_RELOAD(SOC_TIMER1_BASE) - CMSDK_TIMER_VALUE(SOC_TIMER1_BASE);
}

void board_hiresTimerSetPeriod(uint32_t counts)
{
    CMSDK_TIMER_RELOAD(SOC_TIMER1_BASE) = counts;
}

#else
typedef int board_arm_unused_t;
#endif
