/**
 * @file port_context.S
 * The context switch of the Cortex-M port: one routine entered as SVC (a task switching
 * itself out, port.h) and as PendSV (the switch an interrupt asked for).
 *
 * On entry the hardware has stacked r0-r3, r12, lr, pc and xPSR on the task's stack
 * (PSP) and, when the task had used the FPU, reserved room for s0-s15 and FPSCR (lazy:
 * written only if this handler touches the FPU, which it does not). What remains of the
 * task is BASEPRI, r4-r11, EXC_RETURN (its bit 4 says whether the FPU frame is there)
 * and s16-s31 behind it; those go below the hardware frame, and the resulting stack
 * pointer is the task's context, stored in its TCB's first field. Then rtos_pCurrent
 * becomes rtos_pNext, the new task's frame is unstacked in the opposite order and the
 * exception return pops the hardware frame of the new task.
 *
 * BASEPRI is in the frame because the hardware does not stack it and the two entries
 * run with different values: a task that asked for the switch is inside its critical
 * section (BASEPRI at the kernel level) and must find it intact when it continues, a
 * task that was preempted was running unmasked (PendSV only runs when nothing masks it)
 * and must continue unmasked. Without it a task woken by an interrupt resumed its
 * critical section with interrupts on (found 2026-12-08 in QEMU as a timed list cycle).
 *
 * Saved frame, from the context pointer up:
 *     BASEPRI r4 r5 r6 r7 r8 r9 r10 r11 EXC_RETURN [s16..s31] r0 r1 r2 r3 r12 lr pc xPSR [s0..s15 FPSCR pad]
 *
 * rtos_port_initStack builds the same frame for a new task with EXC_RETURN 0xFFFFFFFD
 * (thread mode, PSP, no FPU frame) and BASEPRI at the kernel level (the trampoline
 * enables interrupts) so that the first switch into it is this very return.
 * SVC runs at PORT_PRIO_SVC, above the kernel's mask, so nothing of the kernel level can
 * come between the task's decision and the switch; PendSV runs last of all handlers, and
 * rtos_pNext is whatever the last of them decided.
 */

#include "port_regs.h"

    .syntax unified
    .thumb

    .section .text.rtos_port_switch, "ax"
    .thumb_func
    .global rtos_port_svc
    .global rtos_port_pendSv
    .weak   rtos_pCurrent               /* absent in an SMP build, whose vector table points at the variant below */
    .weak   rtos_pNext
    .type   rtos_port_svc, %function
    .type   rtos_port_pendSv, %function
rtos_port_svc:
rtos_port_pendSv:
#if PORT_CFG_BLACKBOX
    ldr     r0, =0x400d8010             /* WATCHDOG_SCRATCH1: mark the switch entry */
    movs    r1, #0xB7
    str     r1, [r0]
#endif
    mrs     r0, psp
    tst     lr, #EXC_RETURN_NO_FPU_FRAME
    bne     1f
    vstmdb  r0!, {s16-s31}              /* the task had used the FPU: its s16-s31 go with it */
    ldr     r2, =rtos_port_fpuSwitches  /* ... and the lazy FPU statistic counts it (one core here) */
    ldr     r1, [r2]
    adds    r1, #1
    str     r1, [r2]
1:
    mrs     r1, basepri
    stmdb   r0!, {r1, r4-r11, lr}

    ldr     r2, =rtos_pCurrent
    ldr     r3, [r2]
    str     r0, [r3]                    /* rtos_pCurrent->ctx = sp (first TCB field) */
#ifdef PORT_DEBUG_CS
    mov     r4, r3                      /* r4..r6 are reloaded below: free here */
    mov     r5, r1
#endif
    ldr     r1, =rtos_pNext
    ldr     r1, [r1]
    str     r1, [r2]                    /* rtos_pCurrent = rtos_pNext */
    ldr     r0, [r1]                    /* sp = rtos_pNext->ctx */
#ifdef PORT_DEBUG_CS
    mov     r6, r1
    push    {r0, lr}
    mov     r0, r4                      /* from TCB */
    mov     r1, r6                      /* to TCB */
    mov     r2, r5                      /* basepri saved */
    ldr     r3, [sp, #0]
    ldr     r3, [r3]                    /* basepri to be restored: the first word of the new frame */
    bl      rtos_port_switchTrace
    pop     {r0, lr}
#endif

    ldmia   r0!, {r1, r4-r11, lr}
    msr     basepri, r1                 /* the mask the task had: its critical section, or none */
    tst     lr, #EXC_RETURN_NO_FPU_FRAME
    it      eq
    vldmiaeq r0!, {s16-s31}
    msr     psp, r0
#if PORT_CFG_BLACKBOX
    ldr     r2, =0x400d8010
    movs    r3, #0xB8                   /* the new context is loaded, returning into it */
    str     r3, [r2]
#endif
#if defined(__ARM_ARCH_7EM__)
    dsb                                 /* Cortex-M4 r0p1 erratum 838869: no store overlapping the return */
#endif
    isb
    bx      lr
    .size   rtos_port_svc, . - rtos_port_svc


/*
 * The same switch for an SMP build (RTOS_CFG_SMP): the running and the next task are
 * per core (rtos_kernel_pCurrentOf[core], rtos_kernel_pNextOf[core], the core from SIO
 * CPUID) and the kernel lock travels with the critical section (port.h). No PendSV: a
 * switch an interrupt asks for is made in that interrupt's own epilogue (port_irqEntrySmp
 * below), before any other interrupt can run its tail against the pointers of a switch
 * not yet made, and the lock is held throughout, so that the task switched out, which the
 * kernel has marked as not running, has its context saved before another core can pick
 * it. From SVC the task holds the lock already (rtos_port_lockHeld[core]); the handler
 * takes it otherwise, with BASEPRI raised. On the way out the lock stays with a task whose
 * saved BASEPRI is the kernel level (it continues inside its section) and is released for
 * one that runs unmasked. SMP builds point their vector table at these (port_arm.c).
 * RP2350 only (the SIO).
 */
#if defined(PORT_SOC_RP2350)
    .section .text.rtos_port_switch_smp, "ax"
    .thumb_func
    .global rtos_port_switch_smp
    .type   rtos_port_switch_smp, %function
rtos_port_switch_smp:
    mrs     r0, psp
    tst     lr, #EXC_RETURN_NO_FPU_FRAME
    bne     1f
    vstmdb  r0!, {s16-s31}              /* the task had used the FPU: its s16-s31 go with it */
    ldr     r2, =rtos_port_fpuSwitches  /* ... and this core's lazy FPU statistic counts it */
    ldr     r3, =0xd0000000             /* SIO CPUID */
    ldr     r3, [r3]
    ldr     r1, [r2, r3, lsl #2]
    adds    r1, #1
    str     r1, [r2, r3, lsl #2]
1:
    mrs     r1, basepri
    stmdb   r0!, {r1, r4-r11, lr}

    mov     r2, #PORT_BASEPRI_CRITICAL  /* nothing of the kernel level while the pointers change */
    msr     basepri, r2
    isb
    ldr     r2, =0xd0000000             /* SIO CPUID */
    ldr     r2, [r2]
    ldr     r12, =rtos_port_lockHeld
    add     r12, r12, r2, lsl #2        /* &rtos_port_lockHeld[core] */
    ldr     r3, =0xd0000100 + 4 * 31    /* SIO spinlock 31, the kernel lock */
    ldr     r4, [r12]
    cmp     r4, #0
    bne     1f                          /* ours already: SVC from a section, or inherited from the interrupt */
2:  ldr     r4, [r3]                    /* a read claims it when it returns nonzero */
    cmp     r4, #0
    beq     2b
    movs    r4, #1
    str     r4, [r12]
    dmb
1:
    ldr     r4, =rtos_kernel_pCurrentOf
    add     r4, r4, r2, lsl #2
    ldr     r5, [r4]
    str     r0, [r5]                    /* current->ctx = sp */
    ldr     r6, =rtos_kernel_pNextOf
    add     r6, r6, r2, lsl #2
    ldr     r1, [r6]
    str     r1, [r4]                    /* current = next */
    ldr     r0, [r1]                    /* sp = next->ctx */

    ldmia   r0!, {r1, r4-r11, lr}
    cmp     r1, #PORT_BASEPRI_CRITICAL
    beq     3f                          /* the task continues inside its section: the lock goes with it */
    dmb
    movs    r2, #0
    str     r2, [r12]
    str     r3, [r3]                    /* release (any write) */
3:
    msr     basepri, r1
    tst     lr, #EXC_RETURN_NO_FPU_FRAME
    it      eq
    vldmiaeq r0!, {s16-s31}
    msr     psp, r0
    isb
    bx      lr
    .size   rtos_port_switch_smp, . - rtos_port_switch_smp

/* Every interrupt line of an SMP build: the dispatcher in C (on MSP, the thread's frame on
   PSP untouched), then the switch its tail asked for (rtos_port_switchPending[core]),
   made here as the tail of the same exception. r4 goes with lr for the 8 byte alignment. */
    .macro  SMP_IRQ_EPILOGUE name, handler
    .section .text.\name, "ax"
    .thumb_func
    .global \name
    .type   \name, %function
\name:
    push    {r4, lr}
    bl      \handler
    pop     {r4, lr}
    ldr     r0, =0xd0000000             /* SIO CPUID */
    ldr     r0, [r0]
    ldr     r1, =rtos_port_switchPending
    ldr     r2, [r1, r0, lsl #2]
    cbz     r2, 1f
    movs    r2, #0
    str     r2, [r1, r0, lsl #2]
    b       rtos_port_switch_smp        /* ends with bx lr: this exception's return */
1:  bx      lr
    .size   \name, . - \name
    .endm
    SMP_IRQ_EPILOGUE port_irqEntrySmp, port_irqEntry    /* the NVIC lines */
    SMP_IRQ_EPILOGUE port_sysTickSmp, port_sysTick      /* SysTick, a per core exception outside the table */
#endif
