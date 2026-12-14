#ifndef PORT_REGS_INCLUDED
#define PORT_REGS_INCLUDED
/**
 * @file port_regs.h
 * Register access for the Cortex-M port: the core's own system control space, common to
 * every Cortex-M chip, and the chip's peripherals from its soc_*.h, selected by the
 * PORT_SOC_* define arch.mk sets. Only what the port and the HAL use is here; the
 * reference for each is named where it is defined.
 */

/* Plain numbers first: this part is read by the assembler files too. */

/*
 * Interrupt priorities (Armv8-M: 0 is the most urgent; the chip implements the upper
 * PORT_SOC_PRIO_BITS of the byte). The kernel's critical section masks everything at
 * PORT_BASEPRI_CRITICAL and below in urgency, so: 0x00..0x7F never masked, never call the
 * kernel (porting.md); SVC at 0x80 is the solicited context switch, callable from inside
 * a critical section; the kernel level 0x90 is where every RTOS_ISR source lives; PendSV
 * at the lowest level does the switch an interrupt asked for once every handler is done.
 */
#define PORT_PRIO_SVC           0x80
#define PORT_PRIO_KERNEL        0x90
#define PORT_BASEPRI_CRITICAL   0x90
#define PORT_PRIO_PENDSV        0xF0

/** Bit 4 of EXC_RETURN: 1 = basic frame, 0 = extended frame with the FPU state. */
#define EXC_RETURN_NO_FPU_FRAME 0x10

#if defined(PORT_SOC_RP2350)
# define PORT_SOC_IRQS          52      /* NVIC lines, RP2350 datasheet 3.2 */
#elif defined(PORT_SOC_MPS2)
# define PORT_SOC_IRQS          92      /* the AN505's lines in QEMU */
#elif defined(PORT_SOC_STM32F4)
# define PORT_SOC_IRQS          85      /* STM32F401, RM0368 table 38: up to SPI4 at 84 */
#else
# error "port/arm: no SoC selected (arch.mk sets PORT_SOC_*)"
#endif

#ifndef __ASSEMBLER__
#include <stdint.h>

#define PORT_REG(addr)          (*(volatile uint32_t *)(addr))
#define PORT_REG8(addr)         (*(volatile uint8_t *)(addr))
#define RTOS_PORT_STRINGIFY_(x) #x
#define RTOS_PORT_STRINGIFY(x)  RTOS_PORT_STRINGIFY_(x)

/* System control block, SysTick, NVIC, DWT, FPU: Armv8-M Architecture Reference Manual,
   "System Control Space". */
#define SCS_SYST_CSR            PORT_REG(0xE000E010)
#define SCS_SYST_RVR            PORT_REG(0xE000E014)
#define SCS_SYST_CVR            PORT_REG(0xE000E018)
#define SCS_NVIC_ISER(n)        PORT_REG(0xE000E100 + 4u * (n))
#define SCS_NVIC_ICER(n)        PORT_REG(0xE000E180 + 4u * (n))
#define SCS_NVIC_ISPR(n)        PORT_REG(0xE000E200 + 4u * (n))
#define SCS_NVIC_ICPR(n)        PORT_REG(0xE000E280 + 4u * (n))
#define SCS_NVIC_IPR(irq)       PORT_REG8(0xE000E400 + (irq))
#define SCS_ICSR                PORT_REG(0xE000ED04)
#define SCS_VTOR                PORT_REG(0xE000ED08)
#define SCS_AIRCR               PORT_REG(0xE000ED0C)
#define SCS_SCR                 PORT_REG(0xE000ED10)
#define SCR_SLEEPDEEP           (1ul << 2)
#define SCS_CCR                 PORT_REG(0xE000ED14)
#define SCS_SHPR1               PORT_REG(0xE000ED18)   /* MemManage, BusFault, UsageFault, SecureFault */
#define SCS_SHPR2               PORT_REG(0xE000ED1C)   /* byte 3: SVCall */
#define SCS_SHPR3               PORT_REG(0xE000ED20)   /* byte 2: PendSV, byte 3: SysTick */
#define SCS_SHCSR               PORT_REG(0xE000ED24)
#define SCS_CFSR                PORT_REG(0xE000ED28)
#define SCS_HFSR                PORT_REG(0xE000ED2C)
#define SCS_MMFAR               PORT_REG(0xE000ED34)
#define SCS_BFAR                PORT_REG(0xE000ED38)
#define SCS_CPACR               PORT_REG(0xE000ED88)
#define SCS_MPU_TYPE            PORT_REG(0xE000ED90)
#define SCS_MPU_CTRL            PORT_REG(0xE000ED94)
#define SCS_MPU_RNR             PORT_REG(0xE000ED98)
#define SCS_MPU_RBAR            PORT_REG(0xE000ED9C)
#define SCS_MPU_RLAR            PORT_REG(0xE000EDA0)
#define SCS_MPU_MAIR0           PORT_REG(0xE000EDC0)
#define SCS_DEMCR               PORT_REG(0xE000EDFC)
#define SCS_FPCCR               PORT_REG(0xE000EF34)
#define DWT_CTRL                PORT_REG(0xE0001000)
#define DWT_CYCCNT              PORT_REG(0xE0001004)

#define ICSR_PENDSVSET          (1ul << 28)
#define ICSR_PENDSVCLR          (1ul << 27)
#define SYST_CSR_ENABLE         (1ul << 0)
#define SYST_CSR_TICKINT        (1ul << 1)
#define SYST_CSR_CLKSOURCE      (1ul << 2)     /* the processor clock */
#define SHCSR_MEMFAULTENA       (1ul << 16)
#define SHCSR_BUSFAULTENA       (1ul << 17)
#define SHCSR_USGFAULTENA       (1ul << 18)
#define SHCSR_SECUREFAULTENA    (1ul << 19)
#define DEMCR_TRCENA            (1ul << 24)
#define DWT_CTRL_CYCCNTENA      (1ul << 0)
#define CPACR_CP10_CP11_FULL    (0xFul << 20)
#define MPU_CTRL_ENABLE         (1ul << 0)
#define MPU_CTRL_PRIVDEFENA     (1ul << 2)     /* the default map for privileged code outside the regions */
#define MPU_RBAR_XN             (1ul << 0)
#define MPU_RBAR_AP_RO_PRIV     (2ul << 1)     /* AP 10: read-only, privileged only */
#define MPU_RLAR_EN             (1ul << 0)
/* Armv7-M (Cortex-M4): the region's size and rights in RASR, at RLAR's address. */
#define SCS_MPU_RASR            PORT_REG(0xE000EDA0)
#define MPU_V7_RBAR_VALID       (1ul << 4)     /* the region number below is written with the base */
#define MPU_V7_RASR_EN          (1ul << 0)
#define MPU_V7_RASR_SIZE_32     (4ul << 1)     /* 2^(4+1) bytes */
#define MPU_V7_RASR_CB          (3ul << 16)    /* normal memory, write-back (TEX 000) */
#define MPU_V7_RASR_AP_RO_PRIV  (5ul << 24)    /* AP 101: read-only, privileged only */
#define MPU_V7_RASR_XN          (1ul << 28)
#define CFSR_MMARVALID          (1ul << 7)
#define CFSR_DACCVIOL           (1ul << 1)

/* Exception numbers of the vector table (the position of the handler). */
#define PORT_EXC_SVCALL         11u
#define PORT_EXC_PENDSV         14u
#define PORT_EXC_SYSTICK        15u
#define PORT_EXC_IRQ0           16u

#if defined(PORT_SOC_RP2350)
# include "soc_rp2350.h"
#elif defined(PORT_SOC_MPS2)
# include "soc_mps2.h"
#elif defined(PORT_SOC_STM32F4)
# include "soc_stm32f4.h"
#endif
#endif  /* __ASSEMBLER__ */

#endif  /* PORT_REGS_INCLUDED */
