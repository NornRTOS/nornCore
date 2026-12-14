#ifndef SOC_RP2350_INCLUDED
#define SOC_RP2350_INCLUDED
/**
 * @file soc_rp2350.h
 * The RP2350 (Raspberry Pi Pico 2, Pico 2 W) as the port and the HAL see it: the
 * peripheral bases, the registers and the bits that are used, nothing else. Section
 * numbers refer to the RP2350 datasheet (build-date 2024-08); every address was checked
 * against pico-sdk's hardware/regs headers on 2026-12-08. Each APB register has atomic
 * aliases: +0x1000 XOR, +0x2000 set bits, +0x3000 clear bits (section 2.1.3).
 */

#define SOC_NAME                "RP2350"
#define PORT_SOC_PRIO_BITS      4u      /* implemented priority bits: steps of 0x10 */
#define PORT_SOC_CORES          2u

#define SOC_ATOMIC_XOR          0x1000u
#define SOC_ATOMIC_SET          0x2000u
#define SOC_ATOMIC_CLR          0x3000u
#define SOC_SET(reg)            PORT_REG((reg) + SOC_ATOMIC_SET)
#define SOC_CLR(reg)            PORT_REG((reg) + SOC_ATOMIC_CLR)

/* Memory map, section 2.2. */
#define SOC_ROM_BASE            0x00000000u
#define SOC_XIP_BASE            0x10000000u     /* flash, cached, through the QMI's address translation */
#define SOC_XIP_NOTRANSLATE_BASE 0x1C000000u    /* flash, uncached, storage addresses: the whole chip whatever the ROM mapped */
#define SOC_SRAM_BASE           0x20000000u     /* 512 KB striped over banks 0..7 */
#define SOC_SRAM_SIZE           0x00080000u
#define SOC_SRAM_SCRATCH_X      0x20080000u     /* bank 8, 4 KB */
#define SOC_SRAM_SCRATCH_Y      0x20081000u     /* bank 9, 4 KB */

/* APB peripherals, section 2.2 "Address map". */
#define SOC_SYSINFO_BASE        0x40000000u
#define SOC_CLOCKS_BASE         0x40010000u
#define SOC_PSM_BASE            0x40018000u
#define SOC_RESETS_BASE         0x40020000u
#define SOC_IO_BANK0_BASE       0x40028000u
#define SOC_PADS_BANK0_BASE     0x40038000u
#define SOC_XOSC_BASE           0x40048000u
#define SOC_ROSC_BASE           0x400e8000u
#define SOC_PLL_SYS_BASE        0x40050000u
#define SOC_PLL_USB_BASE        0x40058000u
#define SOC_UART0_BASE          0x40070000u
#define SOC_UART1_BASE          0x40078000u
#define SOC_TIMER0_BASE         0x400b0000u
#define SOC_TIMER1_BASE         0x400b8000u
#define SOC_WATCHDOG_BASE       0x400d8000u
#define SOC_POWMAN_BASE         0x40100000u
#define SOC_TICKS_BASE          0x40108000u
#define SOC_SIO_BASE            0xd0000000u
#define SOC_USB_DPRAM_BASE      0x50100000u     /* 4 KB of endpoint buffers and control */
#define SOC_USB_REGS_BASE       0x50110000u
#define SOC_PIO0_BASE           0x50200000u

/* RESETS, section 7.5: a set bit holds the block in reset; RESET_DONE reads 1 when it
   is out and ready. */
#define RESETS_RESET            (SOC_RESETS_BASE + 0x00)
#define RESETS_RESET_DONE       PORT_REG(SOC_RESETS_BASE + 0x08)
#define RESET_IO_BANK0          (1ul << 6)
#define RESET_PADS_BANK0        (1ul << 9)
#define RESET_PLL_SYS           (1ul << 14)
#define RESET_PLL_USB           (1ul << 15)
#define RESET_TIMER0            (1ul << 23)
#define RESET_TIMER1            (1ul << 24)
#define RESET_UART0             (1ul << 26)
#define RESET_USBCTRL           (1ul << 28)

/* Crystal oscillator, section 8.2. */
#define XOSC_CTRL               PORT_REG(SOC_XOSC_BASE + 0x00)
#define XOSC_STATUS             PORT_REG(SOC_XOSC_BASE + 0x04)
#define XOSC_DORMANT            PORT_REG(SOC_XOSC_BASE + 0x08)
#define ROSC_CTRL               PORT_REG(SOC_ROSC_BASE + 0x00)
#define ROSC_CTRL_ENABLE        (0xfabul << 12)
#define ROSC_CTRL_DISABLE       (0xd1eul << 12)
#define ROSC_STATUS             PORT_REG(SOC_ROSC_BASE + 0x1c)
#define ROSC_STATUS_STABLE      (1ul << 31)
#define XOSC_DORMANT_VALUE      0x636f6d61ul    /* "coma": the chip stops until a wake-up event */
#define XOSC_STARTUP            PORT_REG(SOC_XOSC_BASE + 0x0c)
#define XOSC_CTRL_FREQ_1_15MHZ  0xaa0ul
#define XOSC_CTRL_ENABLE        (0xfabul << 12)
#define XOSC_CTRL_DISABLE       (0xd1eul << 12)
#define XOSC_STATUS_STABLE      (1ul << 31)
#define SOC_XOSC_HZ             12000000ul

/* PLL_SYS and PLL_USB, section 8.6: VCO = XOSC / REFDIV * FBDIV, out = VCO / POSTDIV1 /
   POSTDIV2. The same registers for both, at their base. */
#define PLL_CS(b)               PORT_REG((b) + 0x00)
#define PLL_PWR(b)              PORT_REG((b) + 0x04)
#define PLL_FBDIV_INT(b)        PORT_REG((b) + 0x08)
#define PLL_PRIM(b)             PORT_REG((b) + 0x0c)
#define PLL_SYS_CS              PLL_CS(SOC_PLL_SYS_BASE)
#define PLL_SYS_PWR             PLL_PWR(SOC_PLL_SYS_BASE)
#define PLL_SYS_FBDIV_INT       PLL_FBDIV_INT(SOC_PLL_SYS_BASE)
#define PLL_SYS_PRIM            PLL_PRIM(SOC_PLL_SYS_BASE)
#define PLL_CS_LOCK             (1ul << 31)
#define PLL_PWR_PD              (1ul << 0)
#define PLL_PWR_DSMPD           (1ul << 2)
#define PLL_PWR_POSTDIVPD       (1ul << 3)
#define PLL_PWR_VCOPD           (1ul << 5)
#define PLL_PRIM_POSTDIV1_LSB   16
#define PLL_PRIM_POSTDIV2_LSB   12

/* Clocks, section 8.1: CTRL.SRC (bit 0) is the glitchless mux, AUXSRC (bits 5..) the aux
   mux; SELECTED has one bit per source, set for the one in use. */
#define CLK_REF_CTRL            PORT_REG(SOC_CLOCKS_BASE + 0x30)
#define CLK_REF_DIV             PORT_REG(SOC_CLOCKS_BASE + 0x34)
#define CLK_REF_SELECTED        PORT_REG(SOC_CLOCKS_BASE + 0x38)
#define CLK_SYS_CTRL            PORT_REG(SOC_CLOCKS_BASE + 0x3c)
#define CLK_SYS_DIV             PORT_REG(SOC_CLOCKS_BASE + 0x40)
#define CLK_SYS_SELECTED        PORT_REG(SOC_CLOCKS_BASE + 0x44)
#define CLK_PERI_CTRL           PORT_REG(SOC_CLOCKS_BASE + 0x48)
#define CLK_PERI_DIV            PORT_REG(SOC_CLOCKS_BASE + 0x4c)
#define CLK_USB_CTRL            PORT_REG(SOC_CLOCKS_BASE + 0x60)
/* The frequency counter, section 8.1.5: a source counted against clk_ref for 2^INTERVAL us,
   the result in kHz with five fraction bits (hal/arm/power.c measures the LPOSC with it). */
#define CLK_FC0_REF_KHZ         PORT_REG(SOC_CLOCKS_BASE + 0x8c)
#define CLK_FC0_MIN_KHZ         PORT_REG(SOC_CLOCKS_BASE + 0x90)
#define CLK_FC0_MAX_KHZ         PORT_REG(SOC_CLOCKS_BASE + 0x94)
#define CLK_FC0_INTERVAL        PORT_REG(SOC_CLOCKS_BASE + 0x9c)
#define CLK_FC0_SRC             PORT_REG(SOC_CLOCKS_BASE + 0xa0)
#define CLK_FC0_STATUS          PORT_REG(SOC_CLOCKS_BASE + 0xa4)
#define CLK_FC0_RESULT          PORT_REG(SOC_CLOCKS_BASE + 0xa8)
#define CLK_FC0_SRC_LPOSC       14ul
#define CLK_FC0_STATUS_DONE     (1ul << 4)
#define CLK_FC0_STATUS_DIED     (1ul << 28)
#define CLK_USB_DIV             PORT_REG(SOC_CLOCKS_BASE + 0x64)
#define CLK_USB_AUXSRC_PLL_USB  (0ul << 5)
#define CLK_REF_SRC_ROSC        0ul
#define CLK_REF_SRC_XOSC        2ul
#define CLK_REF_SRC_LPOSC       3ul
#define CLK_SYS_SRC_CLK_REF     0ul
#define CLK_SYS_SRC_AUX         1ul
#define CLK_SYS_AUXSRC_PLL_SYS  (0ul << 5)
#define CLK_PERI_AUXSRC_CLK_SYS (0ul << 5)
#define CLK_CTRL_ENABLE         (1ul << 11)
#define CLK_DIV_INT_LSB         16

/* Tick generators, section 8.5: 1 us ticks for the timers and the watchdog from clk_ref. */
#define TICKS_TIMER0_CTRL       PORT_REG(SOC_TICKS_BASE + 0x18)
#define TICKS_TIMER0_CYCLES     PORT_REG(SOC_TICKS_BASE + 0x1c)
#define TICKS_TIMER1_CTRL       PORT_REG(SOC_TICKS_BASE + 0x24)
#define TICKS_TIMER1_CYCLES     PORT_REG(SOC_TICKS_BASE + 0x28)
#define TICKS_WATCHDOG_CTRL     PORT_REG(SOC_TICKS_BASE + 0x30)
#define TICKS_WATCHDOG_CYCLES   PORT_REG(SOC_TICKS_BASE + 0x34)
#define TICKS_CTRL_ENABLE       (1ul << 0)
#define TICKS_CTRL_RUNNING      (1ul << 1)

/* System timers, section 12.8: a 64 bit microsecond counter, four alarms on its low 32
   bits (an alarm fires on equality: a value already passed waits 71 minutes). TIMERAWL/H
   are unlatched reads; TIMELR latches TIMEHR for a pair read. */
#define TIMER_TIMEHW(b)         PORT_REG((b) + 0x00)
#define TIMER_TIMELW(b)         PORT_REG((b) + 0x04)
#define TIMER_ALARM(b, n)       PORT_REG((b) + 0x10 + 4u * (n))
#define TIMER_ARMED(b)          PORT_REG((b) + 0x20)
#define TIMER_TIMERAWH(b)       PORT_REG((b) + 0x24)
#define TIMER_TIMERAWL(b)       PORT_REG((b) + 0x28)
#define TIMER_INTR(b)           PORT_REG((b) + 0x3c)
#define TIMER_INTE(b)           PORT_REG((b) + 0x40)
#define TIMER_INTS(b)           PORT_REG((b) + 0x48)
#define SOC_TIMER_HZ            1000000ul
#define SOC_RUNTIME_HZ          SOC_TIMER_HZ
#define IRQ_TIMER0_ALARM(n)     (0u + (n))      /* NVIC lines, section 3.2 */
#define IRQ_TIMER1_ALARM(n)     (4u + (n))
#define IRQ_USBCTRL             14u
#define IRQ_PIO0_0              15u
#define IRQ_IO_BANK0            21u
#define IRQ_SIO_FIFO            25u
#define IRQ_UART0               33u
#define IRQ_UART1               34u
#define IRQ_POWMAN_POW          44u
#define IRQ_POWMAN_TIMER        45u

/* Watchdog, section 12.9: LOAD in microseconds (tick from TICKS_WATCHDOG), reset of what
   PSM_WDSEL names, SCRATCH0..7 kept across the reset. */
#define WATCHDOG_CTRL           PORT_REG(SOC_WATCHDOG_BASE + 0x00)
#define WATCHDOG_LOAD           PORT_REG(SOC_WATCHDOG_BASE + 0x04)
#define WATCHDOG_REASON         PORT_REG(SOC_WATCHDOG_BASE + 0x08)
#define WATCHDOG_SCRATCH(n)     PORT_REG(SOC_WATCHDOG_BASE + 0x0c + 4u * (n))
#define WATCHDOG_CTRL_TRIGGER   (1ul << 31)
#define WATCHDOG_CTRL_ENABLE    (1ul << 30)
#define WATCHDOG_CTRL_PAUSE_DBG1 (1ul << 26)
#define WATCHDOG_CTRL_PAUSE_DBG0 (1ul << 25)
#define WATCHDOG_CTRL_PAUSE_JTAG (1ul << 24)
#define WATCHDOG_LOAD_MAX       0xFFFFFFul
#define WATCHDOG_REASON_TIMER   (1ul << 0)
#define WATCHDOG_REASON_FORCE   (1ul << 1)
#define PSM_WDSEL               PORT_REG(SOC_PSM_BASE + 0x08)
#define PSM_WDSEL_ALL           0x01fffffful
#define PSM_WDSEL_ROSC          (1ul << 2)
#define PSM_WDSEL_XOSC          (1ul << 3)

/* Power manager, section 6.4: what reset the chip last. */
#define POWMAN_CHIP_RESET       PORT_REG(SOC_POWMAN_BASE + 0x2c)
#define POWMAN_HAD_POR          (1ul << 16)
#define POWMAN_HAD_BOR          (1ul << 17)
#define POWMAN_HAD_RUN_LOW      (1ul << 18)
#define POWMAN_HAD_SWCORE_PD    (1ul << 25)     /* woke from a power-down of the switched core */
/* The power manager (datasheet 6.4): every write carries the password in the top half,
   the SET/CLR aliases too; the always-on timer counts milliseconds from the crystal or
   the low power oscillator (LPOSC) and its alarm can power the chip up (hal/arm/power.c). */
#define POWMAN_PASSWORD         0x5afe0000ul
#define POWMAN_REG(off)         PORT_REG(SOC_POWMAN_BASE + (off))
#define POWMAN_LPOSC            POWMAN_REG(0x28)
#define POWMAN_SEQ_CFG          POWMAN_REG(0x34)
#define POWMAN_STATE            POWMAN_REG(0x38)
#define POWMAN_LPOSC_FREQ_KHZ_INT  POWMAN_REG(0x50)
#define POWMAN_LPOSC_FREQ_KHZ_FRAC POWMAN_REG(0x54)
#define POWMAN_XOSC_FREQ_KHZ_INT   POWMAN_REG(0x58)
#define POWMAN_XOSC_FREQ_KHZ_FRAC  POWMAN_REG(0x5c)
#define POWMAN_SET_TIME(n)      POWMAN_REG(0x60 + 4u * (n))    /* n 0..3: bits 63..48, 47..32, 31..16, 15..0 */
#define POWMAN_READ_TIME_UPPER  POWMAN_REG(0x70)
#define POWMAN_READ_TIME_LOWER  POWMAN_REG(0x74)
#define POWMAN_ALARM_TIME(n)    POWMAN_REG(0x78 + 4u * (n))
#define POWMAN_TIMER            POWMAN_REG(0x88)
#define POWMAN_SCRATCH(n)       POWMAN_REG(0xb0 + 4u * (n))    /* 16 bits of payload under the password */
#define POWMAN_BOOT(n)          POWMAN_REG(0xd0 + 4u * (n))    /* the ROM's boot vector after a power-up: 0 = flash as usual */
#define POWMAN_INTE             POWMAN_REG(0xe4)
#define POWMAN_OFF_SEQ_CFG      0x34u
#define POWMAN_OFF_STATE        0x38u
#define POWMAN_OFF_TIMER        0x88u
#define POWMAN_OFF_INTE         0xe4u
#define POWMAN_TIMER_RUN            (1ul << 1)
#define POWMAN_TIMER_CLEAR          (1ul << 2)
#define POWMAN_TIMER_ALARM_ENAB     (1ul << 4)
#define POWMAN_TIMER_PWRUP_ON_ALARM (1ul << 5)
#define POWMAN_TIMER_ALARM          (1ul << 6)
#define POWMAN_TIMER_USE_LPOSC      (1ul << 8)
#define POWMAN_TIMER_USE_XOSC       (1ul << 9)
#define POWMAN_TIMER_USING_XOSC     (1ul << 16)
#define POWMAN_TIMER_USING_LPOSC    (1ul << 17)
#define POWMAN_STATE_REQ_LSB        4
#define POWMAN_STATE_REQ_IGNORED    (1ul << 8)
#define POWMAN_STATE_BAD_SW_REQ     (1ul << 10)
#define POWMAN_STATE_WAITING        (1ul << 12)
#define POWMAN_STATE_CHANGING       (1ul << 13)
#define POWMAN_SEQ_CFG_HW_PWRUP_SRAM1 (1ul << 0)
#define POWMAN_SEQ_CFG_HW_PWRUP_SRAM0 (1ul << 1)
#define POWMAN_INTE_TIMER           (1ul << 1)
#define SCRATCH_DEEP_SLEEP      0xD5EEul        /* POWMAN_SCRATCH(7): the reset to come is a wake-up (power.c) */
/* For hal/arm/power.c: the clock chain as at boot, after a sleep that stopped it, and the
   time base forward by what the always-on timer counted meanwhile, with the ticks owed
   (inside a critical section). */
void rtos_port_clocksRestore(void);
void rtos_port_timeAdvance(uint32_t us);
#define POWMAN_HAD_WATCHDOG_SWCORE (1ul << 24)

/* GPIO: IO_BANK0 function select (section 9.11, 8 bytes per pin, CTRL at +4) and the
   pads (section 9.11.3, 4 bytes per pin from +4; ISO is set at reset on every pad and
   must be cleared after the pad is configured). */
#define IO_BANK0_GPIO_CTRL(n)   PORT_REG(SOC_IO_BANK0_BASE + 0x04 + 8u * (n))
#define IO_FUNCSEL_UART         2ul
#define IO_FUNCSEL_SIO          5ul
#define IO_FUNCSEL_NULL         0x1ful
#define PADS_BANK0_GPIO(n)      PORT_REG(SOC_PADS_BANK0_BASE + 0x04 + 4u * (n))
#define PADS_ISO                (1ul << 8)
#define PADS_OD                 (1ul << 7)
#define PADS_IE                 (1ul << 6)
#define PADS_DRIVE_4MA          (1ul << 4)
#define PADS_PUE                (1ul << 3)
#define PADS_PDE                (1ul << 2)
#define PADS_SCHMITT            (1ul << 1)
#define SOC_GPIO_COUNT          30u             /* RP2350A: GPIO 0..29 */

/* SIO, section 3.1: single cycle GPIO and the core id. */
#define SIO_CPUID               PORT_REG(SOC_SIO_BASE + 0x000)
#define SIO_GPIO_IN             PORT_REG(SOC_SIO_BASE + 0x004)
#define SIO_GPIO_OUT            PORT_REG(SOC_SIO_BASE + 0x010)
#define SIO_GPIO_OUT_SET        PORT_REG(SOC_SIO_BASE + 0x018)
#define SIO_GPIO_OUT_CLR        PORT_REG(SOC_SIO_BASE + 0x020)
#define SIO_GPIO_OUT_XOR        PORT_REG(SOC_SIO_BASE + 0x028)
#define SIO_GPIO_OE             PORT_REG(SOC_SIO_BASE + 0x030)
#define SIO_GPIO_OE_SET         PORT_REG(SOC_SIO_BASE + 0x038)
#define SIO_GPIO_OE_CLR         PORT_REG(SOC_SIO_BASE + 0x040)
#define SIO_FIFO_ST             PORT_REG(SOC_SIO_BASE + 0x050)
#define SIO_FIFO_WR             PORT_REG(SOC_SIO_BASE + 0x054)
#define SIO_FIFO_RD             PORT_REG(SOC_SIO_BASE + 0x058)
#define SIO_SPINLOCK(n)         PORT_REG(SOC_SIO_BASE + 0x100 + 4u * (n))   /* read: nonzero when claimed by this read, 0 when held; any write releases */
#define SIO_DOORBELL_OUT_SET    PORT_REG(SOC_SIO_BASE + 0x180)   /* ring the other core's bells */
#define SIO_DOORBELL_IN_SET     PORT_REG(SOC_SIO_BASE + 0x188)   /* read: this core's pending bells */
#define SIO_DOORBELL_IN_CLR     PORT_REG(SOC_SIO_BASE + 0x18c)
#define SIO_FIFO_ST_VLD         (1ul << 0)
#define SIO_FIFO_ST_RDY         (1ul << 1)
#define SOC_KERNEL_SPINLOCK     31u
#define SOC_BELL_IPI            (1ul << 0)
#define SOC_BELL_STALL          (1ul << 1)
#define IRQ_SIO_BELL            26u

/* Power manager state machine, section 7.4: core 1 is held off and let go through it. */
#define PSM_FRCE_ON             PORT_REG(SOC_PSM_BASE + 0x00)
#define PSM_FRCE_OFF            PORT_REG(SOC_PSM_BASE + 0x04)
#define PSM_DONE                PORT_REG(SOC_PSM_BASE + 0x0c)
#define PSM_PROC1               (1ul << 24)

/* UART (PL011), section 12.1. */
#define UART_DR(b)              PORT_REG((b) + 0x00)
#define UART_FR(b)              PORT_REG((b) + 0x18)
#define UART_IBRD(b)            PORT_REG((b) + 0x24)
#define UART_FBRD(b)            PORT_REG((b) + 0x28)
#define UART_LCR_H(b)           PORT_REG((b) + 0x2c)
#define UART_CR(b)              PORT_REG((b) + 0x30)
#define UART_IFLS(b)            PORT_REG((b) + 0x34)
#define UART_IMSC(b)            PORT_REG((b) + 0x38)
#define UART_MIS(b)             PORT_REG((b) + 0x40)
#define UART_ICR(b)             PORT_REG((b) + 0x44)
#define UART_FR_BUSY            (1ul << 3)
#define UART_FR_RXFE            (1ul << 4)
#define UART_FR_TXFF            (1ul << 5)
#define UART_LCR_H_FEN          (1ul << 4)
#define UART_LCR_H_WLEN8        (3ul << 5)
#define UART_CR_UARTEN          (1ul << 0)
#define UART_CR_TXE             (1ul << 8)
#define UART_CR_RXE             (1ul << 9)
#define UART_INT_RX             (1ul << 4)
#define UART_INT_RT             (1ul << 6)

/* USB device controller, section 12.7 (the RP2040's controller). Registers at
   SOC_USB_REGS_BASE; the endpoint buffers and their control words in the DPRAM: the
   SETUP packet at 0, the control registers of endpoints 1..15 at 0x08 + 8 * (ep - 1)
   (IN, then OUT at +4), the buffer control words at 0x80 + 8 * ep (IN, then OUT at +4),
   endpoint 0's 64 byte buffer at 0x100, free buffer space from 0x180. */
#define USB_ADDR_ENDP           PORT_REG(SOC_USB_REGS_BASE + 0x00)
#define USB_MAIN_CTRL           PORT_REG(SOC_USB_REGS_BASE + 0x40)
#define USB_SOF_RD              PORT_REG(SOC_USB_REGS_BASE + 0x48)   /* last frame number; the read clears the SOF interrupt */
#define USB_SIE_CTRL            PORT_REG(SOC_USB_REGS_BASE + 0x4c)
#define USB_SIE_STATUS          PORT_REG(SOC_USB_REGS_BASE + 0x50)
#define USB_BUFF_STATUS         PORT_REG(SOC_USB_REGS_BASE + 0x58)
#define USB_EP_STALL_ARM        PORT_REG(SOC_USB_REGS_BASE + 0x68)
#define USB_MUXING              PORT_REG(SOC_USB_REGS_BASE + 0x74)
#define USB_PWR                 PORT_REG(SOC_USB_REGS_BASE + 0x78)
#define USB_INTE                PORT_REG(SOC_USB_REGS_BASE + 0x90)
#define USB_INTS                PORT_REG(SOC_USB_REGS_BASE + 0x98)
#define USB_MAIN_CTRL_CONTROLLER_EN (1ul << 0)
#define USB_SIE_CTRL_EP0_INT_1BUF   (1ul << 29)
#define USB_SIE_CTRL_PULLUP_EN      (1ul << 16)
#define USB_SIE_STATUS_SETUP_REC    (1ul << 17)
#define USB_SIE_STATUS_BUS_RESET    (1ul << 19)
#define USB_MUXING_TO_PHY           (1ul << 0)
#define USB_MUXING_SOFTCON          (1ul << 3)
#define USB_PWR_VBUS_DETECT         (1ul << 2)
#define USB_PWR_VBUS_DETECT_OVERRIDE_EN (1ul << 3)
#define USB_INT_BUFF_STATUS         (1ul << 4)
#define USB_INT_BUS_RESET           (1ul << 12)
#define USB_INT_SETUP_REQ           (1ul << 16)
#define USB_INT_DEV_SOF             (1ul << 17)
#define USB_DPRAM_SETUP             (SOC_USB_DPRAM_BASE + 0x00)
#define USB_DPRAM_EP_CTRL(ep, in)   PORT_REG(SOC_USB_DPRAM_BASE + 0x08 + 8u * ((ep) - 1u) + ((in) ? 0u : 4u))
#define USB_DPRAM_BUF_CTRL(ep, in)  PORT_REG(SOC_USB_DPRAM_BASE + 0x80 + 8u * (ep) + ((in) ? 0u : 4u))
#define USB_DPRAM_EP0_BUF           (SOC_USB_DPRAM_BASE + 0x100)
#define USB_DPRAM_DATA              (SOC_USB_DPRAM_BASE + 0x180)
#define USB_DPRAM_SIZE              0x1000u
#define USB_EP_CTRL_ENABLE          (1ul << 31)
#define USB_EP_CTRL_INT_PER_BUFF    (1ul << 29)
#define USB_EP_CTRL_TYPE_LSB        26
#define USB_BUF_CTRL_FULL           (1ul << 15)
#define USB_BUF_CTRL_LAST           (1ul << 14)
#define USB_BUF_CTRL_DATA1          (1ul << 13)
#define USB_BUF_CTRL_STALL          (1ul << 11)
#define USB_BUF_CTRL_AVAILABLE      (1ul << 10)
#define USB_BUF_CTRL_LENGTH_MASK    0x3FFul

/* The ROM, section 5.4: the table lookup function pointer is the uint16 at 0x16; the
   codes of what the port calls. */
#define ROM_FUNC_REBOOT         ('R' | ('B' << 8))
#define ROM_FUNC_PT_INFO        ('G' | ('P' << 8))      /* get_partition_table_info */
#define ROM_FUNC_FLASH_STORAGE  ('F' | ('A' << 8))      /* flash_runtime_to_storage_addr */
#define ROM_FUNC_EXPLICIT_BUY   ('E' | ('B' << 8))
#define ROM_FLAG_FUNC_ARM_SEC   0x0004u
#define ROM_REBOOT_BOOTSEL      0x0002u
#define ROM_REBOOT_FLASH_UPDATE 0x0004u                 /* p0: the flash address of the partition just written */
#define ROM_REBOOT_NO_RETURN    0x0100u
/* Partition tables and image definitions (datasheet 5.9): the block markers, the IMAGE_DEF
   word's TBYB flag, get_partition_table_info's selectors and the two words per partition. */
#define PICOBIN_BLOCK_START     0xffffded3ul
#define PICOBIN_BLOCK_END       0xab123579ul
#define PICOBIN_IMAGE_TBYB      (1ul << 31)             /* bit 15 of the IMAGE_DEF item's flags */
#define ROM_PT_INFO             0x0001ul
#define ROM_PT_LOCATION_FLAGS   0x0010ul
#define ROM_PT_SINGLE           0x8000ul                /* the partition number in bits 31..24 */
#define ROM_PT_PRESENT          (1ul << 8)              /* in PT_INFO's first word */
#define ROM_PT_FIRST_SECTOR(loc) ((loc) & 0x1FFFul)
#define ROM_PT_LAST_SECTOR(loc)  (((loc) >> 13) & 0x1FFFul)
#define ROM_PT_LINK_TYPE(fl)    (((fl) >> 1) & 3ul)     /* 1: a B partition, LINK_VALUE its A */
#define ROM_PT_LINK_VALUE(fl)   (((fl) >> 3) & 0xFul)
extern const uint32_t rtos_port_imageDef[];             /* port_start.S: this image's IMAGE_DEF block */

/** The microsecond time base, its 64 bit form (read high, low, high until the high half
    stands; interrupts masked by the caller) and the core running this code. */
static inline uint32_t soc_nowUs(void)
{
    return TIMER_TIMERAWL(SOC_TIMER0_BASE);
}
static inline uint64_t soc_runTimeCounter(void)
{
    uint32_t hi, lo;
    do
    {
        hi = TIMER_TIMERAWH(SOC_TIMER0_BASE);
        lo = TIMER_TIMERAWL(SOC_TIMER0_BASE);
    }
    while(hi != TIMER_TIMERAWH(SOC_TIMER0_BASE));
    return ((uint64_t)hi << 32) | lo;
}
static inline uint8_t soc_coreId(void)
{
    return (uint8_t)SIO_CPUID;
}

#endif  /* SOC_RP2350_INCLUDED */
