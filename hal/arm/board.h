#ifndef BOARD_INCLUDED
#define BOARD_INCLUDED
/**
 * @file board.h
 * Board support for the Raspberry Pi Pico 2 W (BOARD=pico2w): RP2350A, 4 MB flash, the
 * CYW43439 radio on GPIO 23/24/25/29, the console on the board's own USB port by default
 * (UART_CFG_USB_CDC, hal/arm/usb_cdc.c) or UART0 on GP0 (TX) and GP1 (RX) through an
 * external adapter (PICO_CONSOLE=uart0; the board has no USB-UART bridge). The on-board LED hangs on the
 * radio chip's GPIO0, not on the RP2350, so BOARD_PIN_LED is GP15 on the header for an
 * external LED; the radio's LED comes with nornWIFI's CYW43 backend.
 *
 * Application timer (the tc applications): TIMER1 alarm 0, a microsecond counter, any
 * rate; the application defines RTOS_ISR(BOARD_APP_TIMER_VECT) and calls
 * board_appTimerStart(hz). The high resolution probe timer (tc10): SysTick at F_CPU,
 * rates above F_CPU / 2^24 (9 Hz at 150 MHz).
 */

#include "gpio.h"
#include "port.h"

#if defined(PORT_SOC_MPS2)
/* QEMU's MPS2 AN505 (BOARD=mps2-an505): the application timer on CMSDK TIMER1 at
   SYSCLK, which also serves as the probe timer; no cycle counter (QEMU has no DWT). */
# define BOARD_NAME     "MPS2 AN505"
# define BOARD_IS_MPS2  1
# define BOARD_PIN_LED  GPIO_PIN(0)
# define BOARD_PIN_BOOT GPIO_PIN(1)
# define BOARD_APP_TIMER_VECT            board_appTimer
# define BOARD_APP_TIMER_CLK_HZ          SOC_SYSCLK_HZ
# define BOARD_APP_TIMER_PRESCALER       1ul
# define BOARD_APP_TIMER_COUNT_HZ        SOC_SYSCLK_HZ
# define BOARD_APP_TIMER_HZ_IS_EXACT(hz) (BOARD_APP_TIMER_COUNT_HZ % (hz) == 0)
void board_appTimerStart(uint32_t hz);
uint32_t board_appTimerElapsed(void);
# define BOARD_HAS_CYCLE_COUNTER         0
# define BOARD_HIRES_TIMER_VECT              BOARD_APP_TIMER_VECT
# define BOARD_HIRES_TIMER_COUNT_HZ          BOARD_APP_TIMER_COUNT_HZ
# define BOARD_HIRES_TIMER_HZ_IS_EXACT(hz)   BOARD_APP_TIMER_HZ_IS_EXACT(hz)
# define board_hiresTimerStart(hz)           board_appTimerStart(hz)
# define board_hiresTimerElapsed()           board_appTimerElapsed()
void board_hiresTimerSetPeriod(uint32_t counts);
#elif defined(PORT_SOC_STM32F4_QEMU)
/* QEMU's Netduino Plus 2 (BOARD=netduinoplus2, STM32F405): the LED on PA10 and the
   button on PB11 as on the board (the model has no GPIO: writes go nowhere, reads are 0).
   The application timer on TIM2's update interrupt at 1 MHz, which also serves as the
   probe timer (SysTick is the tick here); no cycle counter (QEMU has no DWT). */
# define BOARD_NAME     "Netduino Plus 2 (QEMU)"
# define BOARD_IS_NETDUINOPLUS2 1
# define BOARD_PIN_LED  GPIO_PIN_PX(GPIO_PORT_A, 10)
# define BOARD_PIN_BOOT GPIO_PIN_PX(GPIO_PORT_B, 11)
# define BOARD_APP_TIMER_VECT            board_appTimer
# define BOARD_APP_TIMER_CLK_HZ          SOC_TIMER_HZ
# define BOARD_APP_TIMER_PRESCALER       1ul
# define BOARD_APP_TIMER_COUNT_HZ        SOC_TIMER_HZ
# define BOARD_APP_TIMER_HZ_IS_EXACT(hz) (BOARD_APP_TIMER_COUNT_HZ % (hz) == 0)
void board_appTimerStart(uint32_t hz);
uint32_t board_appTimerElapsed(void);
# define BOARD_HAS_CYCLE_COUNTER         0
# define BOARD_HIRES_TIMER_VECT              BOARD_APP_TIMER_VECT
# define BOARD_HIRES_TIMER_COUNT_HZ          BOARD_APP_TIMER_COUNT_HZ
# define BOARD_HIRES_TIMER_HZ_IS_EXACT(hz)   BOARD_APP_TIMER_HZ_IS_EXACT(hz)
# define board_hiresTimerStart(hz)           board_appTimerStart(hz)
# define board_hiresTimerElapsed()           board_appTimerElapsed()
void board_hiresTimerSetPeriod(uint32_t counts);
#elif defined(PORT_SOC_STM32F4)
/* WeAct's Black Pill F401 (BOARD=blackpill_f401): the LED on PC13 (lit when low), the KEY
   button on PA0 (to ground). The application timer on TIM2 channel 1, a compare against
   its free running microsecond count; the probe timer SysTick at F_CPU; the DWT cycle
   counter. */
# define BOARD_NAME     "Black Pill F401"
# define BOARD_IS_BLACKPILL_F401 1
# define BOARD_PIN_LED  GPIO_PIN_PX(GPIO_PORT_C, 13)
# define BOARD_PIN_BOOT GPIO_PIN_PX(GPIO_PORT_A, 0)
# define BOARD_APP_TIMER_VECT            board_appTimer
# define BOARD_APP_TIMER_CLK_HZ          SOC_TIMER_HZ
# define BOARD_APP_TIMER_PRESCALER       1ul
# define BOARD_APP_TIMER_COUNT_HZ        SOC_TIMER_HZ
# define BOARD_APP_TIMER_HZ_IS_EXACT(hz) (BOARD_APP_TIMER_COUNT_HZ % (hz) == 0)
void board_appTimerStart(uint32_t hz);
uint32_t board_appTimerElapsed(void);
# define BOARD_HAS_CYCLE_COUNTER     1
# define BOARD_CYCLES_HZ             F_CPU
# define BOARD_CYCLES_MASK           0xFFFFFFFFul
static inline void board_cycleCounterStart(void) { }
static inline uint32_t board_cycles(void) { return rtos_port_ccount(); }
# define BOARD_HIRES_TIMER_VECT              board_hiresTimer
# define BOARD_HIRES_TIMER_COUNT_HZ          F_CPU
# define BOARD_HIRES_TIMER_HZ_IS_EXACT(hz)   (F_CPU % (hz) == 0  &&  F_CPU / (hz) <= 0x1000000ul)
void board_hiresTimerStart(uint32_t hz);
uint32_t board_hiresTimerElapsed(void);
void board_hiresTimerSetPeriod(uint32_t counts);
void board_hiresTimerStop(void);
#else

#define BOARD_NAME      "Pico 2 W"
#define BOARD_IS_PICO2W 1
#define BOARD_IS_RP2350 1

#define BOARD_PIN_LED   GPIO_PIN(15)
#define BOARD_PIN_BOOT  GPIO_PIN(0)     /* no button on a GPIO: GP0 is the console */

#define BOARD_APP_TIMER_VECT            board_appTimer
#define BOARD_APP_TIMER_CLK_HZ          SOC_TIMER_HZ
#define BOARD_APP_TIMER_PRESCALER       1ul
#define BOARD_APP_TIMER_COUNT_HZ        SOC_TIMER_HZ
#define BOARD_APP_TIMER_HZ_IS_EXACT(hz) (BOARD_APP_TIMER_COUNT_HZ % (hz) == 0)
void board_appTimerStart(uint32_t hz);
/** Counts of the application timer since its last interrupt, for latency measurements. */
uint32_t board_appTimerElapsed(void);

/* Cycle counter (DWT) and the high resolution probe timer (SysTick) for tc10. */
#define BOARD_HAS_CYCLE_COUNTER     1
#define BOARD_CYCLES_HZ             F_CPU
#define BOARD_CYCLES_MASK           0xFFFFFFFFul
static inline void board_cycleCounterStart(void) { }
static inline uint32_t board_cycles(void) { return rtos_port_ccount(); }

#define BOARD_HIRES_TIMER_VECT              board_hiresTimer
#define BOARD_HIRES_TIMER_COUNT_HZ          F_CPU
#define BOARD_HIRES_TIMER_HZ_IS_EXACT(hz)   (F_CPU % (hz) == 0  &&  F_CPU / (hz) <= 0x1000000ul)
void board_hiresTimerStart(uint32_t hz);
uint32_t board_hiresTimerElapsed(void);
void board_hiresTimerSetPeriod(uint32_t counts);
/** Stop it (SysTick is per core: the one of the calling core, which started it). */
void board_hiresTimerStop(void);
#endif  /* PORT_SOC_MPS2 / STM32F4_QEMU / STM32F4 / RP2350 */

#endif  /* BOARD_INCLUDED */
