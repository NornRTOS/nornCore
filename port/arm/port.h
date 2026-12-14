#ifndef RTOS_PORT_INCLUDED
#define RTOS_PORT_INCLUDED
/**
 * @file port.h
 * Arm Cortex-M port of the kernel (Armv7-M and Armv8-M mainline: M3, M4, M7, M33): the
 * critical section, the types and constants the kernel needs. The vector table and the
 * start are in port_start.S, the context switch in port_context.S, the port functions in
 * port_arm.c, the chip (clocks, tick timer, reset, watchdog) in soc_<chip>.c.
 *
 * Interrupt model (nornDocs porting.md "Cortex-M"): a critical section writes BASEPRI to
 * PORT_BASEPRI_CRITICAL and restores the old value afterwards, so every interrupt at the
 * kernel level (PORT_PRIO_KERNEL and lower urgency) is masked while the kernel works, and
 * every interrupt of higher urgency never is and may never call the kernel. The RTOS_ISR
 * sources are attached with rtos_port_attachInterrupt at the kernel level; one dispatcher
 * (port_arm.c) calls the body and then the kernel's interrupt tail.
 *
 * Context switch: every task's saved state is an exception frame on its own stack (PSP),
 * the hardware's eight registers plus BASEPRI (the mask the task had: its critical
 * section when it asked for the switch, none when it was preempted), r4-r11, EXC_RETURN
 * and, when the task has used the FPU, s16-s31 (the hardware stacks s0-s15 lazily). A switch an interrupt asks for is
 * PendSV at the lowest priority, taken once every handler has returned; a switch a task
 * asks for (a blocking call, inside its critical section) is SVC at PORT_PRIO_SVC, just
 * above the mask, so that it happens at once and atomically against the kernel level,
 * exactly as the direct switch of the AVR and Xtensa ports. Both run the same code. The
 * kernel runs on MSP only during start-up; main becomes the idle task on PSP, and every
 * handler runs on MSP (the ISR stack in the linker script), so nothing of a task ever
 * lives on a handler's stack.
 *
 * FPU (M4F, M7, M33): enabled for every task at start, with the hardware's lazy stacking;
 * a task that never uses it costs one test of EXC_RETURN per switch. Interrupt handlers
 * must not use floating point (tc06 checks the rule holds for the kernel).
 */

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "rtos_config.h"
#include "rtos_types.h"
#include "port_regs.h"


/*
 * Defines
 */

/** Smallest stack we accept: a preemption costs the task 208 bytes when it uses the FPU
    (the extended frame, s16-s31, BASEPRI, r4-r11 and EXC_RETURN), 108 otherwise; interrupts themselves run on
    MSP. A console call (uart_putc) services the USB port from the task's stack when the
    console is USB (hal/arm/usb_cdc.c), about 150 bytes more. Measured with tc11 in
    pico2w_plan.md step 2. */
#define RTOS_PORT_MIN_STACK     512u

/** Cores this port can run the kernel on (the SoC's), and whether one kernel over all of
    them (SMP, nornInternal/nornCore/smp_plan.md) is the default: no, a kernel per core
    (AMP) stays the default as on the ESP32; the application sets RTOS_CFG_SMP itself. */
#define RTOS_PORT_CORES         PORT_SOC_CORES
#if PORT_SOC_CORES > 1u
# define RTOS_PORT_SMP          1       /* the primitives below (pico2w_plan.md step 5) */
# define RTOS_PORT_AMP          1       /* and one image per core: hal/amp.h */
#else
# define RTOS_PORT_AMP          0
#endif
/* An AMP build: PORT_AMP_CORE (arch.mk) is 0 in the image that embeds core 1's, 1 in
   core 1's own; a single image has neither. */
#if defined(PORT_AMP_CORE) && PORT_AMP_CORE == 1
# define PORT_IS_AMP_CORE1      1
#else
# define PORT_IS_AMP_CORE1      0
#endif
#if defined(PORT_AMP_CORE) && PORT_AMP_CORE == 0
# define PORT_IS_AMP_CORE0      1
#else
# define PORT_IS_AMP_CORE0      0
#endif
#define RTOS_PORT_SMP_DEFAULT   0
#ifndef RTOS_CFG_SMP
# define RTOS_CFG_SMP           RTOS_PORT_SMP_DEFAULT
#endif
#if RTOS_CFG_SMP && PORT_SOC_CORES < 2u
# error "port/arm: RTOS_CFG_SMP on a one core SoC"
#endif

/** Recommended starting sizes (README "Stacks"): an ordinary task, and one that prints,
    nests calls or uses floating point. Neither is an upper bound. */
#define RTOS_PORT_DEFAULT_STACK 1024u
#define RTOS_PORT_LARGE_STACK   2048u

/** Stack monitor: warn when fewer than this many bytes were never touched; one exception
    frame with the FPU state. */
#define RTOS_PORT_STACK_WARN    144u

/** AAPCS: 8 byte aligned stack at every call boundary and exception frame; with the MPU
    guard the lowest 32 bytes of a stack are a region, so the stack is 32 byte aligned. */
#if RTOS_CFG_STACK_GUARD
# define RTOS_PORT_STACK_ALIGN  32u
#else
# define RTOS_PORT_STACK_ALIGN  8u
#endif

#define RTOS_PORT_WEAK          __attribute__((weak))

/** Data that keeps its value across a reset: .noinit, which _start does not clear. SRAM
    is retained through a watchdog or software reset. */
#define RTOS_PORT_NOINIT        __attribute__((section(".noinit")))

/** Strings are ordinary flash constants; nothing to do. */
#define RTOS_PORT_STR(s)        (s)

/** Run time counter: the chip's free running timer, the same hardware the tick alarm is
    set against (RP2350: TIMER0 in microseconds; MPS2: the dual timer at SYSCLK). */
#define RTOS_PORT_RUNTIME_HZ    SOC_RUNTIME_HZ

/** clz is one instruction (not on M0/M0+: a port to those defines this away). */
#define RTOS_PORT_HIGHEST_BIT(m)    (31 - __builtin_clz((uint32_t)(m)))

/** The scheduler is inlined into the blocking path. */
#define RTOS_PORT_INLINE_SCHEDULE   1

/** Interrupt body definition; the dispatcher in port_arm.c calls it after the handler
    attached with rtos_port_attachInterrupt. */
#define RTOS_ISR(vector)        RTOS_ISR_(vector)
#define RTOS_ISR_(vector)       void vector##_rtosBody(void)


/*
 * Global type definitions
 */

/** Saved context of a task: its stack pointer, at the r4 of the saved frame. Must be the
    first TCB member (port_context.S stores and loads it by the TCB address). */
typedef uint32_t *rtos_port_ctx_t;

/** Saved BASEPRI of a critical section. */
typedef uint32_t rtos_port_cs_t;

typedef uint64_t rtos_port_runtime_t;

/** Interrupt handler as stored by rtos_port_attachInterrupt. */
typedef void (*rtos_port_isr_t)(void);


/*
 * Inline functions
 */

#ifdef PORT_DEBUG_CS
/* Bring-up: how deep in critical sections the running code is, so that a kernel level
   interrupt taken while it is not zero can be reported (port_arm.c). */
extern volatile uint32_t rtos_port_csDepth;
#endif

#if RTOS_CFG_SMP
/* SMP (nornInternal/nornCore/smp_plan.md): a critical section is this core's mask plus
   the one kernel lock, SIO spinlock SOC_KERNEL_SPINLOCK, taken when the mask goes on
   from unmasked and released when it comes off, so that "masked" and "holding the lock"
   are the same state on every core. rtos_port_lockHeld[core] says whether this core has
   it: the interrupt entry takes it after the hardware has masked (port_irqEntry) and
   releases it on the way out, unless its tail asked for a switch, which is then made in
   the same exception with the lock still held (port_irqEntrySmp, port_context.S): the
   kernel has by then marked the task as not running and another core may pick it, so
   its context must be saved before the lock is let go. The SVC switch finds the lock
   held, and either leaves it with a task that continues inside its critical section or
   releases it. A read of the spinlock register claims it when it returns nonzero. */
extern volatile uint32_t rtos_port_lockHeld[RTOS_PORT_CORES];
void rtos_port_lockSpin(void);
static inline uint8_t rtos_port_coreId(void);
static inline void rtos_port_lockAcquire(void)
{
    if(SIO_SPINLOCK(SOC_KERNEL_SPINLOCK) == 0u)
        rtos_port_lockSpin();
    rtos_port_lockHeld[rtos_port_coreId()] = 1u;
    __asm__ __volatile__ ("dmb" : : : "memory");
}
static inline void rtos_port_lockRelease(void)
{
    __asm__ __volatile__ ("dmb" : : : "memory");
    rtos_port_lockHeld[rtos_port_coreId()] = 0u;
    SIO_SPINLOCK(SOC_KERNEL_SPINLOCK) = 1u;
}
/** In a wait that spins masked without the lock (the lock's own wait, the kernel's wait
    for the tick core): a stall request cannot be taken as an interrupt there, so it is
    answered from the wait (rtos_port_stallOtherCore). */
void rtos_port_stallAnswer(void);
static inline void rtos_port_spinHook(void)
{
    if(SIO_DOORBELL_IN_SET & SOC_BELL_STALL)
        rtos_port_stallAnswer();
}
#endif

static inline rtos_port_cs_t rtos_port_enterCritical(void)
{
    /* The output is written before the input is read, so it must not share the input's
       register (early clobber, =&r): without it the compiler may hand both the same one
       and the mask written is the old value, 0, and the section masks nothing (found
       2026-12-08 in QEMU as a corrupted timed list; the board's builds had been lucky). */
    uint32_t old, lvl = PORT_BASEPRI_CRITICAL;
    __asm__ __volatile__ ("mrs %0, basepri\n\tmsr basepri, %1\n\tisb" : "=&r"(old) : "r"(lvl) : "memory");
#if RTOS_CFG_SMP
    if(old < PORT_BASEPRI_CRITICAL)
        rtos_port_lockAcquire();                /* the outermost section of this core */
#endif
#ifdef PORT_DEBUG_CS
    ++ rtos_port_csDepth;
#endif
    return old;
}

#ifdef PORT_DEBUG_CS
void rtos_port_csBroken(uint32_t basepri, uint32_t cs, const void *caller);
#endif
static inline void rtos_port_exitCritical(rtos_port_cs_t cs)
{
#ifdef PORT_DEBUG_CS
    uint32_t cur;
    __asm__ __volatile__ ("mrs %0, basepri" : "=r"(cur));
    if(cur != PORT_BASEPRI_CRITICAL)
        rtos_port_csBroken(cur, cs, __builtin_return_address(0));   /* the section was not masked any more */
    -- rtos_port_csDepth;
#endif
#if RTOS_CFG_SMP
    if(cs < PORT_BASEPRI_CRITICAL)
        rtos_port_lockRelease();
#endif
    __asm__ __volatile__ ("msr basepri, %0" : : "r"(cs) : "memory");
}

static inline void rtos_port_enableInterrupts(void)
{
    uint32_t zero = 0;
#if RTOS_CFG_SMP
    rtos_port_lockRelease();
#endif
    __asm__ __volatile__ ("msr basepri, %0" : : "r"(zero) : "memory");
}

#if RTOS_CFG_SMP
/** This core's mask alone, without the lock: for a read of this core's own state that
    must not be split by a migration (rtos_kernel_current). */
static inline rtos_port_cs_t rtos_port_irqMask(void)
{
    uint32_t old, lvl = PORT_BASEPRI_CRITICAL;
    __asm__ __volatile__ ("mrs %0, basepri\n\tmsr basepri, %1\n\tisb" : "=&r"(old) : "r"(lvl) : "memory");
    return old;
}
static inline void rtos_port_irqRestore(rtos_port_cs_t cs)
{
    __asm__ __volatile__ ("msr basepri, %0" : : "r"(cs) : "memory");
}
#endif

/** Wait for an interrupt with everything unmasked. */
static inline void rtos_port_idleSleep(void)
{
    __asm__ __volatile__ ("wfi" : : : "memory");
}

/** Stop forever with interrupts off. The console is still served by polling (port_arm.c)
    so that a USB console delivers the last lines and still answers the host, which also
    keeps `make upload` able to restart the board into its loader. */
void rtos_port_halt(void) __attribute__((noreturn));

/** The core running this code (SIO CPUID on the RP2350, 0 elsewhere). */
static inline uint8_t rtos_port_coreId(void)
{
    return soc_coreId();
}

/** Read the CPU cycle counter (DWT, enabled by rtos_port_earlyInit). */
static inline uint32_t rtos_port_ccount(void)
{
    return DWT_CYCCNT;
}

/** The exception number being handled, 0 in thread mode. */
static inline uint32_t rtos_port_ipsr(void)
{
    uint32_t v;
    __asm__ __volatile__ ("mrs %0, ipsr" : "=r"(v));
    return v;
}

/** True inside any handler; the dynamic task API refuses calls from there. */
#define RTOS_PORT_IN_ISR()  (rtos_port_ipsr() != 0u)

/** The 64 bit run time count (the SoC's; inline on the RP2350: it is read at every
    context switch). Interrupts masked by the caller. */
static inline rtos_port_runtime_t rtos_port_getRunTimeCounter(void)
{
    return soc_runTimeCounter();
}

#if RTOS_CFG_STACK_GUARD
# if !RTOS_CFG_STACK_CHECK
#  error RTOS_CFG_STACK_GUARD needs RTOS_CFG_STACK_CHECK (the stack bottom is read from the TCB)
# endif
/** Hardware stack guard: MPU region 0 over the lowest 32 bytes of the stack of the task
    about to run, read-only to privileged code (a read of the canary is fine, a store
    faults), so that the first store into them is a MemManage fault and
    RTOS_PANIC_STACK_OVERFLOW with the PC (port_arm.c), also inside a critical section
    (the fault is above every mask). The stacks are 32 byte aligned with the guard
    (RTOS_PORT_STACK_ALIGN), which both MPUs need. Two or three register writes per switch
    plus the barriers. A NULL base (the idle task, whose stack is main's) disarms the
    region. Armv8-M (M33) has base and limit and no "no access"; Armv7-M (M4) has base and
    a power of two size, written with the region number in RBAR. */
extern uint32_t rtos_port_guardBase[RTOS_PORT_CORES];
static inline __attribute__((always_inline)) void rtos_port_stackGuardSet(const uint8_t *base)
{
    const uint32_t b = (uint32_t)base;
    rtos_port_guardBase[rtos_port_coreId()] = b;
# if defined(__ARM_ARCH_8M_MAIN__)
    SCS_MPU_RNR = 0;
    SCS_MPU_RLAR = 0;                                    /* off while the base changes */
    SCS_MPU_RBAR = (b & ~31ul) | MPU_RBAR_AP_RO_PRIV | MPU_RBAR_XN;
    if(b != 0)
        SCS_MPU_RLAR = ((b + 31ul) & ~31ul) | MPU_RLAR_EN;    /* limit = base + 31: one 32 byte granule */
# elif defined(__ARM_ARCH_7EM__)
    SCS_MPU_RNR = 0;
    SCS_MPU_RASR = 0;                                    /* off while the base changes */
    SCS_MPU_RBAR = (b & ~31ul) | MPU_V7_RBAR_VALID | 0u;
    if(b != 0)
        SCS_MPU_RASR = MPU_V7_RASR_XN | MPU_V7_RASR_AP_RO_PRIV | MPU_V7_RASR_CB
                     | MPU_V7_RASR_SIZE_32 | MPU_V7_RASR_EN;
# else
#  error "RTOS_CFG_STACK_GUARD: no MPU code for this Arm architecture"
# endif
    __asm__ __volatile__ ("dsb\n\tisb" : : : "memory");
}
# define RTOS_PORT_SWITCH_HOOK(pNext)   rtos_port_stackGuardSet((pNext)->pStackArea)
#endif

/** Release what rtos_port_initStack allocated for a context: nothing. */
static inline void rtos_port_freeStack(rtos_port_ctx_t ctx)
{
    (void)ctx;
}


/*
 * Global prototypes
 */

/** Switch to rtos_pNext: SVC from a task (inside its critical section), PendSV pending
    from a handler (taken when the last handler returns). */
void rtos_port_switchContext(void);
rtos_port_ctx_t rtos_port_initStack(uint8_t *stackArea, size_t stackSize, void (*entry)(void));
void rtos_port_startTimer(void);
/** Number of tick interrupts taken; with tickless idle fewer than the tick count. */
uint32_t rtos_port_tickInterrupts(void);
/** Tickless idle (RTOS_CFG_TICKLESS): sleep until the next interrupt with the tick alarm
    moved out to \a ticks from now (RTOS_FOREVER: as far as allowed); the missed ticks are
    counted before any handler runs. */
void rtos_port_idleSleepTicks(rtos_tick_t ticks);
/** Called from _start before main: clocks, resets, priorities, the cycle counter. */
void rtos_port_earlyInit(void);
/** The per core part of it (exception priorities, fault handlers, the MPU for the guard,
    the cycle counter): core 0 from rtos_port_earlyInit, core 1 from rtos_port_core1Main. */
void rtos_port_coreInit(void);
#if RTOS_CFG_SMP
/** This core's VTOR onto the SRAM copy of the vector table whose SVC and PendSV entries
    are the SMP switch (port_context.S); made at the first call. */
void rtos_port_smpVectors(void);
#endif
/** Start a PLL on the crystal (RP2350: PLL_USB for the USB console), with the bounded,
    retried lock wait of the port's clock setup; true when locked. */
bool rtos_port_pllStart(uint32_t base, uint32_t resetBit, uint32_t fbdiv, uint32_t pd1, uint32_t pd2);
void rtos_port_reset(void) __attribute__((noreturn));
/** Restart into the chip's USB bootloader (BOOTSEL on the RP2350), for a new image
    without touching the board. Never returns. */
void rtos_port_resetToBootloader(void) __attribute__((noreturn));
uint8_t rtos_port_getResetCause(void);
void rtos_port_wdtStart(uint32_t timeoutMs);
void rtos_port_wdtKick(void);
/** Attach \a handler to NVIC line \a irq at the kernel level and enable it; the handler
    runs through the dispatcher, which calls the kernel's interrupt tail after it. */
void rtos_port_attachInterrupt(uint8_t irq, rtos_port_isr_t handler);
/** Attach \a handler to the SysTick exception at the kernel level (the application's
    high resolution timer in hal/arm/board.c; the tick itself is on the chip's timer). */
void rtos_port_attachSysTick(rtos_port_isr_t handler);
#if RTOS_CFG_SMP
/** Start core \a core (1) with the same image: its own stacks, this image's vector table
    and the bell interrupt, then \a entry (the kernel's idle loop of that core), which
    never returns. */
void rtos_port_startCore(uint8_t core, void (*entry)(void));
/** Interrupt core \a core: its rtos_port_ipiHandler runs there (a doorbell). */
void rtos_port_ipi(uint8_t core);
/** Defined by the kernel: runs in the IPI's interrupt context with the lock held. */
void rtos_port_ipiHandler(void);
/** IPIs sent to and taken by each core; diagnostics for the SMP tests. */
extern uint32_t rtos_port_ipiSent[RTOS_PORT_CORES], rtos_port_ipiTaken[RTOS_PORT_CORES];
/** Park the other core in SRAM, with its interrupts off, until rtos_port_resumeOtherCore(),
    for an operation it must not run beside (a flash write with XIP off, hal/arm/flash.c).
    Call inside a critical section only: holding the lock guarantees the other core is
    not inside one, so it either takes the bell as an interrupt at once or, masked and
    waiting for the lock, answers it from the lock's wait (rtos_port_lockSpin); it cannot
    be stopped with the lock in hand. Before core 1 runs the pair does nothing. */
void rtos_port_stallOtherCore(void);
void rtos_port_resumeOtherCore(void);
#endif
#if defined(PORT_SOC_RP2350) && defined(PORT_OTA_SLOTS)
/** hal/arm/ota.c (OTA builds): the next rtos_port_reset is the ROM's flash update boot of
    the partition at this flash address (0x10000000 + its storage offset), tried first. */
void rtos_port_rebootFlashUpdateAt(uint32_t flashAddr);
#endif

/** How often a task that had used the FPU was switched out with its s16-s31 saved (the
    hardware stacks s0-s15 lazily, the port the rest only when EXC_RETURN says the task had
    the FPU on): the lazy FPU context's cost, counted per core and summed, as the Xtensa
    port counts its FPU owner changes (tc06). */
uint32_t rtos_port_fpuSwitchCount(void);

#if RTOS_PORT_AMP
/** AMP (hal/amp.h): copy core 1's image, a flat binary linked for its SRAM window
    (mem_rp2350_core1.ld: the vector table first), into that window and start core 1 on
    it. Called on core 0 before the kernel starts. The image is checked before anything
    is written: its size against the window, its initial stack pointer inside core 1's
    handler stack bank with room for a frame, its entry inside the copied bytes and past
    the vector table's first words (RTOS_CHECK). A wrong image never runs. */
void rtos_port_startAppCpu(const uint8_t *image, uint32_t size);
/** Ring the other core's cross-core bell (SIO doorbell 2); the receiver's handler,
    attached on its core with rtos_port_attachCrossCore, clears it with
    rtos_port_ackCrossCore. */
void rtos_port_signalOtherCore(void);
void rtos_port_ackCrossCore(void);
void rtos_port_attachCrossCore(rtos_port_isr_t handler);
/** Order this core's memory accesses against the other core's. */
static inline void rtos_port_barrier(void)
{
    __asm__ __volatile__ ("dmb" : : : "memory");
}
#endif
/** Fatal exception report: cause (the exception number), the stacked PC, the fault
    address registers; never returns. */
void rtos_port_fatal(uint32_t cause, const uint32_t *pFrame, uint32_t excReturn) __attribute__((noreturn));

#endif  /* RTOS_PORT_INCLUDED */
