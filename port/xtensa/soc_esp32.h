#ifndef SOC_ESP32_INCLUDED
#define SOC_ESP32_INCLUDED
/**
 * @file soc_esp32.h
 * The ESP32's side of port_regs.h: peripheral base addresses and the register offsets,
 * interrupt sources and memory bounds that differ between the ESP32 and the ESP32-S3
 * (soc_esp32s3.h has the other set; nornInternal/nornCore/port_plan.md the table). Values
 * from the ESP32 TRM and ESP-IDF's soc headers. Usable from C and assembler.
 */

/* Peripheral register base addresses. */
#define DR_REG_DPORT_BASE   0x3FF00000
#define DR_REG_UART_BASE    0x3FF40000
#define DR_REG_GPIO_BASE    0x3FF44000
#define DR_REG_RTCCNTL_BASE 0x3FF48000
#define DR_REG_IO_MUX_BASE  0x3FF49000
#define DR_REG_TIMG0_BASE   0x3FF5F000
#define DR_REG_TIMG1_BASE   0x3FF60000

/* Watchdog write protection key (timer group and RTC watchdogs). */
#define WDT_WKEY            0x50D83AA1

/* RTC_CNTL register offsets that moved on the S3. */
#define SOC_RTC_RESET_STATE_OFF     0x34        /* bits 5..0: reset cause of the PRO CPU */
#define SOC_RTC_STORE2_OFF          0x54
#define SOC_RTC_STORE3_OFF          0x58
#define SOC_RTC_WDTCONFIG0_OFF      0x8C
#define SOC_RTC_WDTWPROTECT_OFF     0xA4
#define SOC_RTC_SW_CPU_STALL_OFF    0xAC

/* Timer group: interrupt enable and clear registers (the timers themselves are at the
   same offsets on both chips). */
#define SOC_TIMG_INT_ENA_OFF        0x98
#define SOC_TIMG_INT_CLR_OFF        0xA4

/* Interrupt matrix: one map register per peripheral source and core, and the number of
   sources it has. */
#define SOC_INTR_MAP_CORE0(src)     (DR_REG_DPORT_BASE + 0x104 + 4 * (src))
#define SOC_INTR_MAP_CORE1(src)     (DR_REG_DPORT_BASE + 0x218 + 4 * (src))
#define SOC_INTR_SOURCES            69
/* The software interrupt lines between the cores (bit 0 raises, 0 clears). */
#define SOC_INTR_FROM_CPU(n)        (DR_REG_DPORT_BASE + 0xDC + 4 * (n))
/* Peripheral clock gates and resets of timer group 1 (bit 15 on both chips). */
#define SOC_PERIP_CLK_EN0           (DR_REG_DPORT_BASE + 0xC0)
#define SOC_PERIP_RST_EN0           (DR_REG_DPORT_BASE + 0xC4)

/* Interrupt sources the port and the HAL use (ESP32 TRM table 3-2). */
#define SOC_SRC_TG0_T0              14
#define SOC_SRC_FROM_CPU0           24
#define SOC_SRC_FROM_CPU1           25
#define SOC_SRC_UART0               34

/* UART0: the receive FIFO is read through the AHB mirror (reads through the DPORT
   address can return stale bytes at high rates; ESP-IDF does the same), the FIFO counts
   are 8 bits wide, and the baud divider counts the APB clock. */
#define SOC_UART_RX_FIFO_ADDR       0x60000000
#define SOC_UART_FIFO_CNT_MASK      0xFF
#define SOC_UART_FIFO_DEPTH         128

/* GPIO: pads 0..39; the IO_MUX function number of plain GPIO. */
#define SOC_GPIO_PADS               40
#define SOC_IO_MUX_FUNC_GPIO        2

/* Data memory bounds (for the stack pointer check of the fatal backtrace). */
#define SOC_DRAM_LOW                0x3FFAE000
#define SOC_DRAM_HIGH               0x40000000

/* The APP CPU's ROM start-up uses the DRAM from the end of the ROM's APP data
   (0x3FFE4350) up to here as its data and stack (measured 2026-11-18). */
#define SOC_ROM_APP_CPU_END         0x3FFE8000

/* AMP: the memory the APP CPU's image may be loaded into (mem_core1.ld). */
#define SOC_CORE1_IRAM_START        0x40090000
#define SOC_CORE1_IRAM_END          0x400A0000
#define SOC_CORE1_DRAM_START        0x3FFC8000
#define SOC_CORE1_DRAM_END          0x3FFDC000

#endif  /* SOC_ESP32_INCLUDED */
