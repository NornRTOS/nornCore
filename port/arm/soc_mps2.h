#ifndef SOC_MPS2_INCLUDED
#define SOC_MPS2_INCLUDED
/**
 * @file soc_mps2.h
 * Arm's MPS2+ board with the AN505 image (Cortex-M33, the IoTKit / SSE-200 subsystem) as
 * QEMU models it (BOARD=mps2-an505): a test bench for port/arm beside the RP2350, with
 * the CMSDK peripherals. Everything is addressed through the secure aliases (bit 28), the
 * state the CPU boots in; TrustZone is never used. Facts from QEMU's hw/arm/mps2-tz.c and
 * hw/arm/armsse.c (stable-8.2) on 2026-12-08: SYSCLK 20 MHz for CPU, SysTick and the
 * CMSDK timers; code SSRAM-0 at 0x00000000 (4 MB, secure alias 0x10000000, the initial
 * VTOR), SSRAM-1 at 0x28000000 (2 MB, alias 0x38000000); 92 interrupt lines.
 *
 * Timers: CMSDK TIMER0 (interrupt 3) is the kernel's tick alarm, the dual timer's first
 * half runs free as the 20 MHz time base (32 bit, read as a down counter), CMSDK TIMER1
 * (interrupt 4) is the application timer of hal/arm/board.h.
 */

#define SOC_NAME                "MPS2 AN505"
#define PORT_SOC_CORES          1u

#define SOC_CODE_BASE           0x10000000u
#define SOC_SRAM_BASE           0x38000000u
#define SOC_SRAM_SIZE           0x00200000u

#define SOC_TIMER0_BASE         0x50000000u     /* CMSDK timer: tick alarm */
#define SOC_TIMER1_BASE         0x50001000u     /* CMSDK timer: application timer */
#define SOC_DUALTIMER_BASE      0x50002000u     /* time base */
#define SOC_WATCHDOG_BASE       0x40081000u     /* CMSDK watchdog (the non-secure one, reachable from secure code) */
#define SOC_GPIO0_BASE          0x50100000u     /* CMSDK GPIO (unimplemented in QEMU: writes vanish) */
#define SOC_UART0_BASE          0x50200000u     /* CMSDK UART */
#define IRQ_TIMER0              3u
#define IRQ_TIMER1              4u
#define IRQ_DUALTIMER           5u
#define IRQ_UART0_RX            32u
#define IRQ_UART0_TX            33u

#define SOC_SYSCLK_HZ           20000000ul
#define SOC_RUNTIME_HZ          SOC_SYSCLK_HZ

/* CMSDK timer (hw/timer/cmsdk-apb-timer.c): a 32 bit down counter at the APB clock,
   interrupt when it reaches 0 and reloads. */
#define CMSDK_TIMER_CTRL(b)     PORT_REG((b) + 0x00)
#define CMSDK_TIMER_VALUE(b)    PORT_REG((b) + 0x04)
#define CMSDK_TIMER_RELOAD(b)   PORT_REG((b) + 0x08)
#define CMSDK_TIMER_INTSTATUS(b) PORT_REG((b) + 0x0c)  /* write 1 to clear */
#define CMSDK_TIMER_CTRL_EN     (1ul << 0)
#define CMSDK_TIMER_CTRL_IRQEN  (1ul << 3)

/* CMSDK dual timer (hw/timer/cmsdk-apb-dualtimer.c), timer 1 of the pair. */
#define DUAL_LOAD               PORT_REG(SOC_DUALTIMER_BASE + 0x00)
#define DUAL_VALUE              PORT_REG(SOC_DUALTIMER_BASE + 0x04)
#define DUAL_CONTROL            PORT_REG(SOC_DUALTIMER_BASE + 0x08)
#define DUAL_CONTROL_SIZE32     (1ul << 1)
#define DUAL_CONTROL_MODE_PERIODIC (1ul << 6)
#define DUAL_CONTROL_ENABLE     (1ul << 7)

/* CMSDK watchdog (hw/watchdog/cmsdk-apb-watchdog.c): an interrupt at the first timeout,
   a reset at the second when the interrupt is still there. */
#define WDOG_LOAD               PORT_REG(SOC_WATCHDOG_BASE + 0x00)
#define WDOG_VALUE              PORT_REG(SOC_WATCHDOG_BASE + 0x04)
#define WDOG_CONTROL            PORT_REG(SOC_WATCHDOG_BASE + 0x08)
#define WDOG_INTCLR             PORT_REG(SOC_WATCHDOG_BASE + 0x0c)
#define WDOG_LOCK               PORT_REG(SOC_WATCHDOG_BASE + 0xc00)
#define WDOG_CONTROL_INTEN      (1ul << 0)
#define WDOG_CONTROL_RESEN      (1ul << 1)
#define WDOG_UNLOCK             0x1ACCE551ul

/* CMSDK UART (hw/char/cmsdk-apb-uart.c). */
#define CMSDK_UART_DATA(b)      PORT_REG((b) + 0x00)
#define CMSDK_UART_STATE(b)     PORT_REG((b) + 0x04)
#define CMSDK_UART_CTRL(b)      PORT_REG((b) + 0x08)
#define CMSDK_UART_INTSTATUS(b) PORT_REG((b) + 0x0c)   /* write 1 to clear */
#define CMSDK_UART_BAUDDIV(b)   PORT_REG((b) + 0x10)
#define CMSDK_UART_STATE_TXFULL (1ul << 0)
#define CMSDK_UART_STATE_RXFULL (1ul << 1)
#define CMSDK_UART_CTRL_TX_EN   (1ul << 0)
#define CMSDK_UART_CTRL_RX_EN   (1ul << 1)
#define CMSDK_UART_CTRL_RX_INTEN (1ul << 3)
#define CMSDK_UART_INT_RX       (1ul << 1)

/* CMSDK GPIO (the layout; QEMU leaves the AN505's unimplemented). */
#define CMSDK_GPIO_DATAOUT      PORT_REG(SOC_GPIO0_BASE + 0x04)
#define CMSDK_GPIO_OUTENSET     PORT_REG(SOC_GPIO0_BASE + 0x10)
#define CMSDK_GPIO_OUTENCLR     PORT_REG(SOC_GPIO0_BASE + 0x14)
#define CMSDK_GPIO_DATA         PORT_REG(SOC_GPIO0_BASE + 0x00)

/** The 20 MHz time base as a count up: the dual timer counts down from 0xFFFFFFFF. */
static inline uint32_t soc_now(void)
{
    return ~DUAL_VALUE;
}
static inline uint32_t soc_nowUs(void)
{
    return soc_now() / (SOC_SYSCLK_HZ / 1000000ul);
}
static inline uint8_t soc_coreId(void)
{
    return 0;
}
/** The 64 bit run time (soc_mps2.c extends the 32 bit counter). */
uint64_t soc_runTimeCounter(void);

#endif  /* SOC_MPS2_INCLUDED */
