#ifndef POWER_INCLUDED
#define POWER_INCLUDED
/**
 * @file power.h
 * Deep sleep: the chip off except its real time clock, woken by that clock after a given
 * time. Waking is a reset: RAM and every task are gone, the application starts from main()
 * and sees RTOS_RESET_DEEP_SLEEP in rtos_getResetCause(). Variables that must survive are
 * declared POWER_RTC_DATA and live in memory the sleep keeps powered; after a power-on
 * reset their content is whatever the memory held, so the application validates them (a
 * magic number). This is how a battery powered node is built: wake, measure, send, sleep.
 *
 *   ESP32    the RTC timer on the 150 kHz RC slow clock, calibrated against the crystal
 *            before each sleep (about 7 ms), so the sleep time is right to a tenth of a
 *            percent; 8 KB of RTC slow memory for POWER_RTC_DATA; the digital domain, the
 *            radio, the fast RTC memory and VDD_SDIO (the flash) are powered down, about
 *            10 uA on the module. Implemented in hal/xtensa/power.c after ESP-IDF's
 *            rtc_sleep.c. The APP CPU (AMP) is off too. Wake-up by a pin is not here yet.
 *   RP2350   the power manager (POWMAN): the switched core, the XIP cache and SRAM bank 0
 *            off, SRAM bank 1 kept for POWER_RTC_DATA (4 KB at its top, port/arm/rp2350.ld),
 *            woken by the always-on timer running from the 32 kHz oscillator (LPOSC),
 *            measured against the crystal before the sleep (33 ms by the clock block's
 *            frequency counter, with the tasks running); waking is a reset through the
 *            ROM, 46 ms from the alarm to main(). Also a light sleep, power_lightSleep():
 *            the crystal, the PLLs and the ring oscillator stopped, the processor waiting
 *            on the LPOSC until the alarm, RAM and the tasks kept, execution continues
 *            with the tick caught up, 5-7 ms after the alarm. Implemented in hal/arm/power.c
 *            (tc24); one core builds, the radio stopped first by the application. Not
 *            measured with a current meter yet.
 *   STM32F4  the RTC on the 32.768 kHz crystal (LSE; the internal LSI, measured against
 *            the crystal's microseconds, when no crystal starts), whose wake-up timer ends
 *            both sleeps. Deep sleep is Standby, everything off but the backup domain;
 *            POWER_RTC_DATA is a section of SRAM copied into the RTC's 20 backup registers
 *            and back by the boot (80 bytes at most, checked by the linker script); waking
 *            is a reset seen in PWR's SBF; sleeps beyond 32 s end by the RTC's alarm, 28
 *            days at most (POWER_DEEP_SLEEP_MAX_MS). Light sleep is Stop with the low power regulator:
 *            every core clock stopped, RAM kept, the crystal, the PLL, the time base and
 *            the tick put back afterwards and the USB console attached afresh.
 *            power_timeMs() is the RTC calendar. Implemented in hal/arm/power_stm32f4.c
 *            (tc24 on the Black Pill F401). The independent watchdog runs on in both.
 *   AVR      not available: the kernel's tick runs on a timer the sleep modes stop, and a
 *            tick source that keeps running (Timer2 on a 32 kHz crystal, or an external
 *            RTC) is planned, not built (nornInternal/nornCore/kernel_plan.md step 9).
 *
 *   power_deepSleep(ms)      flushes the console, stops the kernel and sleeps; never returns
 *   power_lightSleep(ms)     RP2350, STM32F4: clocks stopped, everything kept; returns the time slept
 *   power_timeMs()           RP2350, STM32F4: the always-on timer's (the RTC's) milliseconds, through both sleeps
 *   power_slowClockPeriod()  the calibrated period of the clock that keeps time in the sleep
 *   POWER_RTC_DATA           attribute for a variable kept through the sleep (ESP32, RP2350, STM32F4)
 *
 * A light sleep of any length is slept in full. Afterwards the tick is caught up a second
 * at a time, one tick after the other (3.6 million for an hour at 1 kHz), with the
 * interrupts and the woken tasks let in between the seconds: after hours of sleep the
 * catch-up takes seconds, and the watchdog, where it runs through the sleep, bounds the
 * sleep anyway.
 *
 * Light sleep (CPU and clocks stopped, RAM kept, execution continues) exists on the RP2350
 * and the STM32F4; RTOS_CFG_TICKLESS skips ticks but keeps the CPU clocked. README "Low power".
 *
 * Two cores. The clocks and the power of the chip are one of each, so with a kernel per
 * core (AMP, hal/amp.h) the sleeps are core 0's (the ESP32's PRO CPU) and nothing here can
 * be called from the second core's image: a call is a compile error there. The second core
 * asks core 0 by the application's own means (hal/amp.h's shared memory) and core 0
 * decides. A deep sleep from core 0 stops the second core where it is, without notice, and
 * both start again from the reset; an application whose second core must finish something
 * first (a flash write) waits for it before it calls. power_lightSleep() is not available
 * in either image of an AMP pair on the RP2350: the second core would run on from the
 * stopped clocks. With RTOS_CFG_SMP on the RP2350 none of this is built (a link error).
 */

#include <stdint.h>

#if defined(PORT_AMP_CORE) && PORT_AMP_CORE == 1
# define POWER_CORE0_ONLY   __attribute__((error("hal/power.h: not from the second core of an AMP pair: the chip's clocks and power are core 0's")))
#else
# define POWER_CORE0_ONLY
#endif
#if defined(PORT_AMP_CORE)
# define POWER_ONE_KERNEL   __attribute__((error("power_lightSleep: not in an AMP build: the other core would run on from the stopped clocks")))
#else
# define POWER_ONE_KERNEL
#endif

/** The longest deep sleep. STM32F4: 28 days, what the RTC's alarm (day of the month and
    time) tells apart in every month; a longer one is a fault (RTOS_CHECK) and sleeps this
    long when the checks are built out. The other chips take every value. */
#if defined(PORT_SOC_STM32F4)
# define POWER_DEEP_SLEEP_MAX_MS    2419200000ul
#else
# define POWER_DEEP_SLEEP_MAX_MS    0xFFFFFFFFul
#endif

#if defined(__XTENSA__)
# define POWER_RTC_DATA     __attribute__((section(".rtc.data")))
#elif defined(__arm__)
# define POWER_RTC_DATA     __attribute__((section(".power.data")))
#endif

/** Deep sleep for @p ms milliseconds, then a reset with RTOS_RESET_DEEP_SLEEP. Call from a
    task or from main() before rtos_start(); interrupts are masked and nothing runs
    afterwards. The console output is flushed first. ESP32, RP2350 and STM32F4. */
void power_deepSleep(uint32_t ms) __attribute__((noreturn)) POWER_CORE0_ONLY;

#if defined(__arm__)
/** RP2350: light sleep for @p ms milliseconds: the crystal, the PLLs and the ring
    oscillator stopped, the processor waiting on the 32 kHz LPOSC, RAM and the tasks kept,
    woken by the always-on timer's alarm; execution continues here with the time base and
    the tick caught up, and the woken tasks scheduled. From a task. The radio must be
    stopped first (nornWIFI). The USB console is attached afresh on the way back: 150 ms of
    detachment inside the sleep's critical section (the host would not notice less), then
    about half a second until the host has enumerated it and reads again; lines printed
    meanwhile wait in the console's ring (1 KB), so an application that sleeps again at once
    loses what the ring cannot hold. One core builds. Returns the milliseconds the
    always-on timer counted, the wake-up included. STM32F4: Stop mode, woken by the RTC;
    the same afterwards (the crystal, the PLL, TIM5 and the tick, the console). */
uint32_t power_lightSleep(uint32_t ms) POWER_ONE_KERNEL;
/** RP2350: the always-on timer's milliseconds: it runs through both sleeps, from the
    crystal while awake and from the calibrated 32 kHz oscillator while asleep; what a
    wake-up reads to know how long it slept. STM32F4: the RTC calendar since 2000-01-01, in
    steps of 244 us. */
uint64_t power_timeMs(void) POWER_CORE0_ONLY;
#endif

/** The period of the clock that keeps time in the sleep, in microseconds as Q13.19:
    ESP32 about 6.67 us for the 150 kHz RC oscillator, measured against the crystal over
    1024 cycles (7 ms) before every sleep; RP2350 about 30.5 us for the 32 kHz LPOSC
    (33.6 us on the board measured, the LPOSC is a few percent off nominal), counted by the
    clock block's frequency counter for 33 ms at the first call and kept
    (power_deepSleep measures again; the tasks run meanwhile); STM32F4 30.5 us for the LSE
    crystal, or the LSI measured against TIM5 over 64 ms. An application that reads
    the sleep clock itself uses the same value. */
uint32_t power_slowClockPeriod(void) POWER_CORE0_ONLY;

#endif  /* POWER_INCLUDED */
