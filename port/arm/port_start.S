/**
 * @file port_start.S
 * Vector table, image header and entry of a nornOS image on a Cortex-M.
 *
 * The table is what the chip's boot (the ROM on the RP2350, the reset on others) reads
 * first: the initial MSP and the reset handler, then the exceptions and PORT_SOC_IRQS
 * interrupt lines, all through one dispatcher (port_irqEntry, port_arm.c) that finds
 * the attached handler. On the RP2350 the ROM also wants an IMAGE_DEF block within the
 * first 4 KB of the image, or it stays in BOOTSEL without a word (datasheet 5.9.5
 * "minimum viable image metadata": executable, secure, Arm, RP2350, one block looping
 * to itself); it follows the table here.
 *
 * _start: the vector table address into VTOR, MSP on the ISR stack, PSP on the main
 * stack with CONTROL.SPSEL so that main (the idle task to be) runs as a task on PSP and
 * every handler on MSP, the FPU on, .data copied and .bss cleared, then the chip's
 * early setup in C and main. Kernel level interrupts are masked (BASEPRI) until the
 * kernel enables them.
 */

#include "port_regs.h"

    .syntax unified
    .thumb

    .section .vectors, "a"
    .align  7                           /* VTOR needs 128 byte alignment for up to 16 IRQs, more for more: the section starts the image */
    .global _vector_table
_vector_table:
    .word   _isr_stack_top              /*  0 initial MSP */
    .word   _start                      /*  1 reset */
    .word   port_nmi                    /*  2 */
    .word   port_hardFault              /*  3 */
    .word   port_memManage              /*  4 */
    .word   port_busFault               /*  5 */
    .word   port_usageFault             /*  6 */
    .word   port_secureFault            /*  7 (Armv8-M) */
    .word   0, 0, 0                     /*  8..10 reserved */
    .word   rtos_port_svc               /* 11 SVCall: the solicited context switch */
    .word   port_debugMon               /* 12 */
    .word   0                           /* 13 reserved */
    .word   rtos_port_pendSv            /* 14 PendSV: the switch an interrupt asked for */
    .word   port_sysTick                /* 15 SysTick */
    .rept   PORT_SOC_IRQS
    .word   port_irqEntry
    .endr

#if defined(PORT_SOC_RP2350) && !(defined(PORT_AMP_CORE) && PORT_AMP_CORE == 1)
    /* The ROM's image definition (datasheet 5.9.5.1). rtos_port_imageDef[1] bit 31 is the
       "try before you buy" flag an update image carries (hal/arm/ota.c, tools/ota_image.py
       --tbyb); the ROM clears it in flash when the image is bought (explicit_buy). */
    .align  2
    .global rtos_port_imageDef
rtos_port_imageDef:
    .word   0xffffded3                  /* PICOBIN block start */
    .word   0x10210142                  /* IMAGE_DEF: type 0x42, 1 word, EXE | secure | Arm | RP2350 */
    .word   0x000001ff                  /* LAST item: the items before it are 1 word */
    .word   0x00000000                  /* link to the next block: itself */
    .word   0xab123579                  /* PICOBIN block end */
#endif


    .section .text.rtos_port_start, "ax"
    .thumb_func
    .global _start
    .type   _start, %function
_start:
    ldr     r0, =PORT_BASEPRI_CRITICAL
    msr     basepri, r0
#if defined(PORT_SOC_STM32F4)
    /* The ROM's DFU loader jumps here after ":leave" without a reset and leaves its
       SysTick and its NVIC lines running, at priority 0, which BASEPRI does not mask:
       one of them before .bss is cleared would go through a pointer the loader left in
       our RAM. SysTick off, every line disabled and its pending bit cleared. */
    ldr     r1, =0xE000E010             /* SYST_CSR */
    movs    r0, #0
    str     r0, [r1]
    ldr     r1, =0xE000E180             /* NVIC_ICER0..2, then ICPR0..2 at +0x100 */
    mvn     r0, #0
    str     r0, [r1]
    str     r0, [r1, #4]
    str     r0, [r1, #8]
    str     r0, [r1, #0x100]
    str     r0, [r1, #0x104]
    str     r0, [r1, #0x108]
    dsb
    isb
#endif
#if defined(PORT_SOC_RP2350) && defined(PORT_AMP_CORE) && PORT_AMP_CORE == 1
    /* Core 1 of an AMP pair, started by core 0 (rtos_port_startAppCpu) with the chip set
       up: the watchdog and the black box are core 0's. */
    .macro  BB_MARK m
    .endm
#elif defined(PORT_SOC_RP2350)
    /* The ROM reboots into a freshly written image through the watchdog and can leave it
       running: an image whose .bss takes a few milliseconds to clear at the ROSC clock
       was reset before rtos_port_earlyInit got to switch it off, over and over, with
       nothing ever reaching the USB console (measured 2026-12-08: images with a .bss
       above about 5 KB never came up). Off first, before anything that takes time. */
    ldr     r0, =0x400db000             /* WATCHDOG_CTRL, atomic clear alias */
    ldr     r1, =0x40000000             /* ENABLE */
    str     r1, [r0]
#endif
#if defined(PORT_SOC_RP2350) && PORT_CFG_BLACKBOX
    /* The black box starts here: a boot counter in WATCHDOG_SCRATCH3 (0xC0DE0000 | n),
       a mark per step in SCRATCH1, the watchdog armed at 3 s so that a boot that dies
       anywhere comes back here; the fourth boot in a row goes to BOOTSEL by itself, and
       the marks tell the next image how far this one got. */
    ldr     r4, =0x400d8000             /* WATCHDOG */
    ldr     r0, [r4, #0x18]             /* SCRATCH3 */
    ldr     r1, =0xC0DE0000
    lsrs    r2, r0, #16
    lsls    r2, r2, #16
    cmp     r2, r1
    ite     eq
    addeq   r0, r0, #1
    orrne   r0, r1, #1
    str     r0, [r4, #0x18]
    ldr     r1, =0x40108000             /* TICKS: the watchdog's microsecond tick from clk_ref */
    movs    r2, #12
    str     r2, [r1, #0x34]
    movs    r2, #1
    str     r2, [r1, #0x30]
    ldr     r1, =3000000
    str     r1, [r4, #0x04]             /* LOAD 3 s */
    ldr     r1, =0x47000000             /* ENABLE | PAUSE_DBG0 | PAUSE_DBG1 | PAUSE_JTAG */
    str     r1, [r4, #0x00]
    uxth    r0, r0
    cmp     r0, #3
    bls     1f
    ldr     r0, =_isr_stack_top         /* the fourth boot in a row: to BOOTSEL (needs a stack), with
                                           SCRATCH1 still holding the last mark of the boot before */
    msr     msp, r0
    bl      rtos_port_resetToBootloader
1:
    movs    r1, #0xA1
    str     r1, [r4, #0x10]             /* SCRATCH1 = mark A1: _start running */
    .macro  BB_MARK m
    movs    r1, #\m
    str     r1, [r4, #0x10]
    .endm
#elif !(defined(PORT_SOC_RP2350) && defined(PORT_AMP_CORE) && PORT_AMP_CORE == 1)
    .macro  BB_MARK m
    .endm
#endif
    ldr     r0, =_vector_table
    ldr     r1, =0xE000ED08             /* VTOR */
    str     r0, [r1]
    ldr     r0, =_isr_stack_top
    msr     msp, r0
    ldr     r0, =_stack_top
    msr     psp, r0
    movs    r0, #2                      /* CONTROL: privileged, SPSEL = PSP in thread mode */
    msr     control, r0
    isb
    BB_MARK 0xA2

    /* FPU: CP10 and CP11 full access (CPACR), lazy stacking stays on (FPCCR reset value). */
    ldr     r1, =0xE000ED88
    ldr     r0, [r1]
    orr     r0, r0, #(0xF << 20)
    str     r0, [r1]
    dsb
    isb
    BB_MARK 0xA3

    /* .data from its load address in flash. */
    ldr     r0, =_data_start
    ldr     r1, =_data_end
    ldr     r2, =_data_lma
1:  cmp     r0, r1
    bcs     2f
    ldr     r3, [r2], #4
    str     r3, [r0], #4
    b       1b
2:
    BB_MARK 0xA4
    /* .bss */
    ldr     r0, =_bss_start
    ldr     r1, =_bss_end
    movs    r2, #0
3:  cmp     r0, r1
    bcs     4f
    str     r2, [r0], #4
    b       3b
4:
    BB_MARK 0xA5
    bl      rtos_port_earlyInit
    BB_MARK 0xAF
    bl      main
5:  b       5b
    .size   _start, . - _start


/*
 * Fault entries: the frame the hardware stacked (on MSP or PSP by EXC_RETURN bit 2) and
 * EXC_RETURN itself to rtos_port_fatal with the exception number as the cause.
 */
    .macro  FAULT name, cause
    .section .text.\name, "ax"
    .thumb_func
    .global \name
    .type   \name, %function
\name:
    tst     lr, #4
    ite     eq
    mrseq   r1, msp
    mrsne   r1, psp
    mov     r2, lr
    movs    r0, #\cause
    b       rtos_port_fatal
    .size   \name, . - \name
    .endm

    FAULT   port_nmi,         2
    FAULT   port_hardFault,   3
    FAULT   port_memManage,   4
    FAULT   port_busFault,    5
    FAULT   port_usageFault,  6
    FAULT   port_secureFault, 7
    FAULT   port_debugMon,    12


/*
 * SMP: entry of core 1 when it runs the same image (rtos_port_startCore). The ROM's launch
 * handed it our vector table, MSP on scratch X and this address; core 0 has set up the
 * clocks, .data and .bss. Only this core's own: the mask, PSP on its idle stack, the FPU,
 * then rtos_port_core1Main in C (port_arm.c), which never returns.
 */
#if defined(PORT_SOC_RP2350)
    .section .text.rtos_port_start_core1, "ax"
    .thumb_func
    .global _start_core1
    .type   _start_core1, %function
_start_core1:
    ldr     r0, =PORT_BASEPRI_CRITICAL
    msr     basepri, r0
    ldr     r0, =rtos_port_core1StackTop
    ldr     r0, [r0]
    msr     psp, r0
    movs    r0, #2
    msr     control, r0
    isb
    ldr     r1, =0xE000ED88             /* CPACR: this core's FPU */
    ldr     r0, [r1]
    orr     r0, r0, #(0xF << 20)
    str     r0, [r1]
    dsb
    isb
    bl      rtos_port_core1Main
1:  b       1b
    .size   _start_core1, . - _start_core1
#endif
