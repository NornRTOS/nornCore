#ifndef SOC_ESP32S3_INCLUDED
#define SOC_ESP32S3_INCLUDED
/**
 * @file soc_esp32s3.h
 * The ESP32-S3's side of port_regs.h, the same names as soc_esp32.h with the S3's values
 * (ESP32-S3 TRM, ESP-IDF v5.5.2 soc headers; nornInternal/nornCore/port_plan.md has the
 * table of differences). Usable from C and assembler.
 *
 * The S3 has no DPORT: the system registers are at DR_REG_SYSTEM_BASE and the interrupt
 * matrix has a block per core. Peripherals start at 0x60000000.
 */

/* Peripheral register base addresses. */
#define DR_REG_UART_BASE        0x60000000
#define DR_REG_GPIO_BASE        0x60004000
#define DR_REG_RTCCNTL_BASE     0x60008000
#define DR_REG_IO_MUX_BASE      0x60009000
#define DR_REG_TIMG0_BASE       0x6001F000
#define DR_REG_TIMG1_BASE       0x60020000
#define DR_REG_USB_JTAG_BASE    0x60038000
#define DR_REG_SYSTEM_BASE      0x600C0000
#define DR_REG_INTERRUPT_BASE   0x600C2000
#define DR_REG_EXTMEM_BASE      0x600C4000

/* Watchdog write protection keys: timer group and RTC watchdogs, and the super watchdog
   (RTC_CNTL_SWD_CONF 0xB4 / SWD_WPROTECT 0xB8), which the S3 adds and which must be fed
   or disabled. */
#define WDT_WKEY                0x50D83AA1
#define SWD_WKEY                0x8F1D312A
#define SOC_RTC_SWD_CONF_OFF        0xB4
#define SOC_RTC_SWD_WPROTECT_OFF    0xB8
#define SOC_RTC_SWD_AUTO_FEED_EN    (1 << 31)

/* RTC_CNTL register offsets that moved from the ESP32. */
#define SOC_RTC_RESET_STATE_OFF     0x38
#define SOC_RTC_STORE2_OFF          0x58
#define SOC_RTC_STORE3_OFF          0x5C
#define SOC_RTC_WDTCONFIG0_OFF      0x98
#define SOC_RTC_WDTWPROTECT_OFF     0xB0
#define SOC_RTC_SW_CPU_STALL_OFF    0xBC

/* Timer group: interrupt enable and clear registers. */
#define SOC_TIMG_INT_ENA_OFF        0x70
#define SOC_TIMG_INT_CLR_OFF        0x7C

/* Interrupt matrix: one map register per peripheral source, a block per core. */
#define SOC_INTR_MAP_CORE0(src)     (DR_REG_INTERRUPT_BASE + 4 * (src))
#define SOC_INTR_MAP_CORE1(src)     (DR_REG_INTERRUPT_BASE + 0x1000 + 4 * (src))
#define SOC_INTR_SOURCES            99
#define SOC_INTR_FROM_CPU(n)        (DR_REG_SYSTEM_BASE + 0x30 + 4 * (n))
#define SOC_PERIP_CLK_EN0           (DR_REG_SYSTEM_BASE + 0x18)
#define SOC_PERIP_RST_EN0           (DR_REG_SYSTEM_BASE + 0x20)

/* Interrupt sources (ESP-IDF soc/interrupts.h for the esp32s3). */
#define SOC_SRC_TG0_T0              50
#define SOC_SRC_UART0               27
#define SOC_SRC_FROM_CPU0           79
#define SOC_SRC_FROM_CPU1           80

/* UART0: FIFO read directly, 10 bit FIFO counts, and a clock of its own (UART_CLK_CONF,
   offset 0x78): the crystal, so that the baud rate stands when the CPU moves to the PLL. */
#define SOC_UART_RX_FIFO_ADDR       DR_REG_UART_BASE
#define SOC_UART_FIFO_CNT_MASK      0x3FF
#define SOC_UART_FIFO_DEPTH         128
#define SOC_UART_SCLK_HZ            40000000

/* GPIO: pads 0..48 (22..25 do not exist); plain GPIO is IO_MUX function 1, and the
   IO_MUX registers are regular: 0x04 + 4 * pad. */
#define SOC_GPIO_PADS               49
#define SOC_IO_MUX_FUNC_GPIO        1

/* Data memory bounds: the DRAM window; the ROM keeps its data and stack from 0x3FCE9710. */
#define SOC_DRAM_LOW                0x3FC88000
#define SOC_DRAM_HIGH               0x3FD00000
#define SOC_ROM_APP_CPU_END         0x3FCF0000      /* not measured on the S3 (port_plan.md step 3) */

/* AMP: the APP CPU's half (port_plan.md step 3; the layout is not written yet). */
#define SOC_CORE1_IRAM_START        0x40390000
#define SOC_CORE1_IRAM_END          0x403A0000
#define SOC_CORE1_DRAM_START        0x3FCC0000
#define SOC_CORE1_DRAM_END          0x3FCE0000

/* Second core control (SYSTEM_CORE_1_CONTROL_0/1): run stall, clock gate, reset, and the
   boot address the ROM's APP start-up jumps to. */
#define SOC_CORE1_CONTROL_0         (DR_REG_SYSTEM_BASE + 0x00)
#define SOC_CORE1_CONTROL_1         (DR_REG_SYSTEM_BASE + 0x04)
#define SOC_CORE1_RUNSTALL          (1 << 0)
#define SOC_CORE1_CLKGATE_EN        (1 << 1)
#define SOC_CORE1_RESETING          (1 << 2)

#endif  /* SOC_ESP32S3_INCLUDED */
