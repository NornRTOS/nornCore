/**
 * @file port_arm.c
 * The Cortex-M port's functions common to every chip: the interrupt dispatcher and the
 * attach table, the switch request, the initial stack frame, the fatal exception report.
 * The chip's clocks, tick timer, reset and watchdog are in soc_<chip>.c.
 */

#include <string.h>
#include "rtos.h"
#include "rtos_kernel.h"
#if RTOS_PORT_AMP
# include "amp.h"
#endif
#include "rtos_assert.h"
#include "uart.h"
#if PORT_IS_AMP_CORE1
/* Core 1 of an AMP pair has no console (the UART and the USB port are core 0's): the
   reports of this file go nowhere, and a fatal error stops the core (hal/amp.h). */
# define uart_puts(s)       ((void)(s))
# define uart_putc(c)       ((void)(c))
# define uart_putU32(v)     ((void)(v))
# define uart_putHex8(v)    ((void)(v))
# define uart_flush()       ((void)0)
#endif


/*
 * Local data
 */

static rtos_port_isr_t _isrTable[PORT_SOC_IRQS];
static rtos_port_isr_t _sysTickHandler;
#if RTOS_CFG_STACK_GUARD
uint32_t rtos_port_guardBase[RTOS_PORT_CORES];
#endif

#if RTOS_CFG_SMP
/* SMP: the vector table in SRAM with the switch handlers replaced by the SMP variant
   (port_context.S), both cores' VTOR on it; the kernel lock's slow path; the bell
   interrupt that carries the IPI (bit 0) and the stall request (bit 1); core 1's idle
   stack and entry. */
extern const uint32_t _vector_table[];
extern void rtos_port_switch_smp(void);
extern void _start_core1(void);
void soc_launchCore1(uint32_t vtor, uint32_t sp, uint32_t pc);
static uint32_t _ramVectors[PORT_EXC_IRQ0 + PORT_SOC_IRQS] __attribute__((aligned(512)));
uint32_t rtos_port_ipiSent[RTOS_PORT_CORES], rtos_port_ipiTaken[RTOS_PORT_CORES];
volatile uint32_t rtos_port_lockHeld[RTOS_PORT_CORES];
volatile uint32_t rtos_port_switchPending[RTOS_PORT_CORES];   /* set by rtos_port_switchContext in a handler, made by port_irqEntrySmp */
extern void port_irqEntrySmp(void);
extern void port_sysTickSmp(void);
# ifndef RTOS_PORT_CORE1_STACK
#  define RTOS_PORT_CORE1_STACK RTOS_PORT_LARGE_STACK    /* idle, the kernel's switch, a few calls */
# endif
static uint32_t _core1Stack[RTOS_PORT_CORE1_STACK / 4u] __attribute__((aligned(8)));
uint32_t *rtos_port_core1StackTop = &_core1Stack[RTOS_PORT_CORE1_STACK / 4u];
static void (*_core1Entry)(void);
static volatile uint32_t _stallRequest, _stalled;

static volatile uint32_t _core1Started;

/** The lock's slow path: this core is masked (BASEPRI) but does not hold the lock, the
    one state in which it cannot take the stall bell as an interrupt, so the wait answers
    the bell itself (rtos_port_spinHook): the requester holds the lock for the whole
    stall, this core would not have got it meanwhile anyway (found 2026-12-09 as a
    possible deadlock between a core spinning here and one in rtos_port_stallOtherCore). */
void rtos_port_lockSpin(void)
{
    while(SIO_SPINLOCK(SOC_KERNEL_SPINLOCK) == 0u)
        rtos_port_spinHook();
}

void rtos_port_smpVectors(void);
void rtos_port_smpVectors(void)
{
    uint32_t i;
    if(_ramVectors[1] == 0)
    {
        for(i = 0; i < PORT_EXC_IRQ0; ++i)
            _ramVectors[i] = _vector_table[i];
        for(; i < PORT_EXC_IRQ0 + PORT_SOC_IRQS; ++i)
            _ramVectors[i] = (uint32_t)port_irqEntrySmp;
        _ramVectors[PORT_EXC_SVCALL] = (uint32_t)rtos_port_switch_smp;
        _ramVectors[PORT_EXC_PENDSV] = (uint32_t)rtos_port_switch_smp;   /* never pended in an SMP build */
        _ramVectors[PORT_EXC_SYSTICK] = (uint32_t)port_sysTickSmp;       /* the same epilogue as the IRQs */
    }
    SCS_VTOR = (uint32_t)_ramVectors;
    __asm__ __volatile__ ("dsb\n\tisb" : : : "memory");
}

/** The other core's stall: spun in SRAM, since the reason is usually that the flash is
    about to be unreadable, with PRIMASK set as well so that nothing above the kernel
    level (a fault handler aside) can run from flash meanwhile. */
static void __attribute__((section(".ramfunc"), noinline)) stallSpin(void)
{
    uint32_t primask;
    __asm__ __volatile__ ("mrs %0, primask\n\tcpsid i" : "=r"(primask) : : "memory");
    _stalled = 1;
    __asm__ __volatile__ ("dmb" : : : "memory");
    while(_stallRequest)
        ;
    _stalled = 0;
    __asm__ __volatile__ ("dmb\n\tmsr primask, %0" : : "r"(primask) : "memory");
}

/** The stall bell, answered by port_irqEntry before it takes the lock: the requester
    holds it (rtos_port_stallOtherCore is called inside a critical section). */
void rtos_port_stallAnswer(void)
{
    SIO_DOORBELL_IN_CLR = SOC_BELL_STALL;
    stallSpin();
}

static void stallCheck(void)
{
    rtos_port_spinHook();
}

static void bellIsr(void)
{
    if(SIO_DOORBELL_IN_SET & SOC_BELL_IPI)
    {
        SIO_DOORBELL_IN_CLR = SOC_BELL_IPI;
        ++ rtos_port_ipiTaken[rtos_port_coreId()];
        rtos_port_ipiHandler();
    }
}

void rtos_port_ipi(uint8_t core)
{
    ++ rtos_port_ipiSent[core];
    __asm__ __volatile__ ("dmb" : : : "memory");
    SIO_DOORBELL_OUT_SET = SOC_BELL_IPI;       /* the other core's bell */
}

/* Nothing to park before core 1 runs (hal_flashInit from main, before rtos_start): the
   wait for _stalled would never end. Core 0 is always up. */
static bool otherCoreUp(void)
{
    return rtos_port_coreId() != 0  ||  _core1Started;
}

void rtos_port_stallOtherCore(void)
{
    if(!otherCoreUp())
        return;
    _stallRequest = 1;
    __asm__ __volatile__ ("dmb" : : : "memory");
    SIO_DOORBELL_OUT_SET = SOC_BELL_STALL;
    while(!_stalled)
        ;
}

void rtos_port_resumeOtherCore(void)
{
    if(!otherCoreUp())
        return;
    _stallRequest = 0;
    __asm__ __volatile__ ("dmb" : : : "memory");
    while(_stalled)
        ;
}

void rtos_port_core1Main(void);
void rtos_port_core1Main(void)
{
    rtos_port_lockAcquire();                    /* masked from the start: the lock goes with it */
    rtos_port_coreInit();                       /* this core's priorities, faults, MPU, DWT, the SMP vectors */
    rtos_port_attachInterrupt(IRQ_SIO_BELL, bellIsr);   /* this core's NVIC */
    _core1Entry();
    rtos_port_halt();
}

void rtos_port_startCore(uint8_t core, void (*entry)(void))
{
    RTOS_CHECK(core == 1  &&  entry != NULL, core, (uintptr_t)entry);
    _core1Entry = entry;
    rtos_port_attachInterrupt(IRQ_SIO_BELL, bellIsr);   /* core 0's bell: the IPIs from core 1 */
    __asm__ __volatile__ ("dsb" : : : "memory");
    soc_launchCore1((uint32_t)_ramVectors, SOC_SRAM_SCRATCH_X + 0x1000u, (uint32_t)_start_core1 | 1u);   /* MSP: scratch X, core 1's handler stack */
    _core1Started = 1;                          /* from here a stall request is answered (its lock wait at the latest) */
}
#endif

#ifndef PORT_CFG_BLACKBOX
# define PORT_CFG_BLACKBOX 0
#endif
#if PORT_CFG_BLACKBOX
void rtos_port_bbMark(uint32_t m);
void rtos_port_bbStore(uint8_t i, uint32_t v);
# define BB_MARK(m)         rtos_port_bbMark(m)
# define BB_STORE(i, v)     rtos_port_bbStore(i, v)
#else
# define BB_MARK(m)         ((void)0)
# define BB_STORE(i, v)     ((void)0)
#endif


/*
 * Interrupts
 */

/** Every NVIC line of the vector table lands here, on MSP, with the task's registers
    stacked by the hardware: the attached handler, then the kernel's tail, which pends
    PendSV when a task of higher priority became ready. The exception number is the
    line plus 16. */
#ifdef PORT_DEBUG_CS
volatile uint32_t rtos_port_csDepth;
typedef struct { uint8_t exc, from, to, saved, restored; uint32_t tick; } switchTrace_t;
static switchTrace_t _swTrace[24];
static uint8_t _swHead;
void rtos_port_switchTrace(const rtos_tcb_t *from, const rtos_tcb_t *to, uint32_t saved, uint32_t restored);
void rtos_port_switchTrace(const rtos_tcb_t *from, const rtos_tcb_t *to, uint32_t saved, uint32_t restored)
{
    switchTrace_t *e = &_swTrace[_swHead];
    _swHead = (uint8_t)((_swHead + 1u) % 24u);
    e->exc = (uint8_t)rtos_port_ipsr(); e->from = rtos_kernel_taskId(from); e->to = rtos_kernel_taskId(to);
    e->saved = (uint8_t)saved; e->restored = (uint8_t)restored; e->tick = rtos_getTick();
}
void rtos_port_csBroken(uint32_t basepri, uint32_t cs, const void *caller)
{
    uint8_t i;
    const uint32_t pc = (uint32_t)caller;
    uart_puts("\r\nlast switches (exc from>to saved/restored @tick):");
    for(i = 0; i < 24; ++i)
    {
        const switchTrace_t *e = &_swTrace[(_swHead + i) % 24u];
        uart_puts(e->exc == 11 ? "\r\n  svc " : "\r\n  pendsv "); uart_putU32(e->from); uart_putc('>'); uart_putU32(e->to);
        uart_putc(' '); uart_putHex8(e->saved); uart_putc('/'); uart_putHex8(e->restored); uart_puts(" @"); uart_putU32(e->tick);
    }
    uart_puts("\r\nCRITICAL SECTION BROKEN: basepri 0x"); uart_putHex8((uint8_t)basepri);
    uart_puts(" saved 0x"); uart_putHex8((uint8_t)cs); uart_puts(" task "); uart_putU32(rtos_kernel_taskId(rtos_kernel_current()));
    uart_puts(" exit at 0x"); for(i = 0; i < 4; ++i) uart_putHex8((uint8_t)(pc >> (24 - 8 * i)));
    uart_puts("\r\n");
    rtos_port_halt();
}
#endif

#if RTOS_CFG_SMP
/* Around the handler of every kernel level exception on this core, port_irqEntry and
   port_sysTick alike (SysTick is a per core exception outside the NVIC table, and it went
   past this until 2026-12-09: its handler ran without the lock and a switch it asked for
   waited for the next interrupt). Masked by the hardware: the lock follows (a kernel level
   interrupt never nests in another, so this core cannot hold it here, but the test is
   cheap and keeps the rule in one place), and BASEPRI says so to the handler's own
   critical sections (they must not take it again). The stall bell is answered before the
   lock is taken: its requester holds the lock. */
static inline void smpEnter(bool bell)
{
    uint32_t lvl = PORT_BASEPRI_CRITICAL;
    __asm__ __volatile__ ("msr basepri, %0\n\tisb" : : "r"(lvl) : "memory");
    if(bell)
        stallCheck();
    if(!rtos_port_lockHeld[rtos_port_coreId()])
        rtos_port_lockAcquire();
# if RTOS_CFG_TICKLESS
    if(rtos_port_coreId() != 0)
        rtos_kernel_coreWaking();               /* core 0 may be in a tickless sleep: it counts first */
# endif
}

/* After the tail: the lock is let go unless the tail asked for a switch, which the
   assembler epilogue (port_irqEntrySmp, port_sysTickSmp) makes with the lock held. */
static inline void smpLeave(void)
{
    uint32_t zero = 0;
    if(!rtos_port_switchPending[rtos_port_coreId()])
        rtos_port_lockRelease();
    __asm__ __volatile__ ("msr basepri, %0" : : "r"(zero) : "memory");
}
#endif

/* Cortex-M4 r0p0/r0p1 erratum 838869: a store (a peripheral's flag cleared, say) that
   overlaps the exception return can let the core vector to the wrong interrupt; a dsb
   before the return, as ARM advises. Nothing on the Armv8-M cores. */
#if defined(__ARM_ARCH_7EM__)
# define PORT_EXC_RETURN_BARRIER() __asm__ __volatile__ ("dsb" : : : "memory")
#else
# define PORT_EXC_RETURN_BARRIER() do { } while(0)
#endif

void port_irqEntry(void);
void port_irqEntry(void)
{
    const uint32_t irq = rtos_port_ipsr() - PORT_EXC_IRQ0;
    const rtos_port_isr_t h = _isrTable[irq];
    BB_MARK(0xB4);
#if RTOS_CFG_SMP
    smpEnter(irq == IRQ_SIO_BELL);
#endif
    if(h != NULL)
        h();
    else
        SCS_NVIC_ICER(irq / 32u) = 1ul << (irq % 32u);    /* a stray line: off, not a hang */
    rtos_kernel_isrTailInline();
#if RTOS_CFG_SMP
    smpLeave();
#endif
    PORT_EXC_RETURN_BARRIER();
}

void port_sysTick(void);
void port_sysTick(void)
{
#if RTOS_CFG_SMP
    smpEnter(false);
#endif
    if(_sysTickHandler != NULL)
        _sysTickHandler();
    rtos_kernel_isrTailInline();
#if RTOS_CFG_SMP
    smpLeave();
#endif
    PORT_EXC_RETURN_BARRIER();
}

void rtos_port_attachInterrupt(uint8_t irq, rtos_port_isr_t handler)
{
    const rtos_port_cs_t cs = rtos_port_enterCritical();
    _isrTable[irq] = handler;
    SCS_NVIC_ICPR(irq / 32u) = 1ul << (irq % 32u);
    SCS_NVIC_IPR(irq) = PORT_PRIO_KERNEL;
    SCS_NVIC_ISER(irq / 32u) = 1ul << (irq % 32u);
    rtos_port_exitCritical(cs);
}

void rtos_port_attachSysTick(rtos_port_isr_t handler)
{
    const rtos_port_cs_t cs = rtos_port_enterCritical();
    _sysTickHandler = handler;
    SCS_SHPR3 = (SCS_SHPR3 & 0x00FFFFFFul) | ((uint32_t)PORT_PRIO_KERNEL << 24);
    rtos_port_exitCritical(cs);
}


/*
 * Context switch
 */

void rtos_port_switchContext(void)
{
    if(rtos_port_ipsr() == 0u)
    {
        /* A task, inside its critical section: SVC is above the mask and switches now.
           We are back here, still inside the section, when this task runs again. */
        BB_MARK(0xB5);
        __asm__ __volatile__ ("svc 0" : : : "memory");
        BB_MARK(0xB9);
    }
    else
    {
        BB_MARK(0xB6);
#if RTOS_CFG_SMP
        /* A handler: port_irqEntrySmp makes the switch as this interrupt's own tail. */
        rtos_port_switchPending[rtos_port_coreId()] = 1u;
#else
        /* A handler: PendSV runs when the last handler has returned, with rtos_pNext as
           the last one left it. */
        SCS_ICSR = ICSR_PENDSVSET;
        __asm__ __volatile__ ("dsb\n\tisb" : : : "memory");
#endif
    }
}

rtos_port_ctx_t rtos_port_initStack(uint8_t *stackArea, size_t stackSize, void (*entry)(void))
{
    /* The frame port_context.S unstacks: BASEPRI, r4-r11 and EXC_RETURN, then the
       hardware's r0-r3, r12, lr, pc, xPSR. The hardware frame ends 8 byte aligned at the
       top. The task starts masked (BASEPRI at the kernel level); the trampoline enables. */
    uint32_t * const top = (uint32_t *)((uintptr_t)(stackArea + stackSize) & ~7ul);
    uint32_t * const sp = top - 18;
    uint8_t i;

    sp[0] = PORT_BASEPRI_CRITICAL;              /* BASEPRI */
    for(i = 1; i < 9; ++i)
        sp[i] = 0;                              /* r4..r11 */
    sp[9] = 0xFFFFFFFDul;                       /* EXC_RETURN: thread mode, PSP, no FPU frame */
    sp[10] = sp[11] = sp[12] = sp[13] = 0;      /* r0..r3 */
    sp[14] = 0;                                 /* r12 */
    sp[15] = 0;                                 /* lr: the trampoline never returns */
    sp[16] = (uint32_t)entry & ~1ul;            /* pc */
    sp[17] = 0x01000000ul;                      /* xPSR: Thumb */
    return sp;
}


/* The switch paths of port_context.S count a saved FPU half frame here, per core. */
uint32_t rtos_port_fpuSwitches[2];
uint32_t rtos_port_fpuSwitchCount(void)
{
    return rtos_port_fpuSwitches[0] + rtos_port_fpuSwitches[1];
}

/*
 * Halt and faults
 */

#if RTOS_PORT_AMP && !RTOS_CFG_SMP
/* ---- AMP (hal/amp.h): one image per core ---------------------------------------------- */
# define BELL_CROSS     (1ul << 2)      /* the link's bell; bits 0 and 1 are the SMP build's */
# if PORT_IS_AMP_CORE0
extern uint8_t _amp_core1_start[], _amp_core1_size[];
void soc_launchCore1(uint32_t vtor, uint32_t sp, uint32_t pc);
void rtos_port_startAppCpu(const uint8_t *image, uint32_t size)
{
    const uint32_t base = (uint32_t)_amp_core1_start, win = (uint32_t)_amp_core1_size;
    uint32_t sp, pc;
    RTOS_CHECK(image != NULL  &&  size >= 8u  &&  (size & 3u) == 0  &&  size <= win, (uintptr_t)image, size);
    sp = *(const uint32_t *)image;              /* the vector table: MSP, then the reset handler */
    pc = *(const uint32_t *)(image + 4);
    /* The initial MSP inside core 1's handler stack bank (scratch X, 4 KB), 8 byte aligned,
       with room for an exception frame below it: the bank's bottom itself is not a stack
       (the first push goes below it), its top is. The reset handler inside the bytes that
       are copied, not merely inside the window (the rest of the window is whatever SRAM
       held), and past the two words of the table it is read from; Thumb. */
    RTOS_CHECK(sp >= SOC_SRAM_SCRATCH_X + 128u  &&  sp <= SOC_SRAM_SCRATCH_X + 0x1000u  &&  (sp & 7u) == 0, sp, 0);
    RTOS_CHECK(pc - base >= 8u  &&  pc - base < size  &&  (pc & 1u) != 0, pc, base);
    memcpy((void *)base, image, size);
    __asm__ __volatile__ ("dsb" : : : "memory");
    soc_launchCore1(base, sp, pc);
}
# else
void rtos_port_startAppCpu(const uint8_t *image, uint32_t size)
{
    RTOS_CHECK(0, (uintptr_t)image, size);      /* core 1 starts nobody: hal/amp.c calls this on core 0 */
}
# endif
void rtos_port_signalOtherCore(void)
{
    __asm__ __volatile__ ("dmb" : : : "memory");
    SIO_DOORBELL_OUT_SET = BELL_CROSS;
}
void rtos_port_ackCrossCore(void)
{
    SIO_DOORBELL_IN_CLR = BELL_CROSS;
}
void rtos_port_attachCrossCore(rtos_port_isr_t handler)
{
    rtos_port_attachInterrupt(IRQ_SIO_BELL, handler);   /* this core's NVIC */
}
#endif  /* AMP */

void rtos_port_halt(void)
{
    /* Interrupts off for good. uart_flush is polled: a console that needs servicing to
       deliver and to answer its host (the USB port, hal/arm/usb_cdc.c) keeps doing so;
       a UART is already done and this is a plain spin. */
    __asm__ __volatile__ ("cpsid i" : : : "memory");
    for(;;)
        uart_flush();
}

static void putHex32(uint32_t v)
{
    uint8_t i;
    uart_puts("0x");
    for(i = 0; i < 4; ++i)
        uart_putHex8((uint8_t)(v >> (24 - 8 * i)));
}

void rtos_port_fatal(uint32_t cause, const uint32_t *pFrame, uint32_t excReturn)
{
    static const char * const names[] =
    { "?", "?", "NMI", "HardFault", "MemManage", "BusFault", "UsageFault", "SecureFault",
      "?", "?", "?", "?", "DebugMonitor" };

#if RTOS_CFG_STACK_GUARD
    /* A store into the guard region: the stack overflow the MPU was armed for. The panic
       carries the task and the PC of the store; the fault registers are cleared so a
       later fault reports itself. */
    if(cause == 4u  &&  (SCS_CFSR & (CFSR_DACCVIOL | CFSR_MMARVALID)) == (CFSR_DACCVIOL | CFSR_MMARVALID)
       &&  rtos_port_guardBase[rtos_port_coreId()] != 0  &&  SCS_MMFAR - rtos_port_guardBase[rtos_port_coreId()] < 32ul)
    {
        SCS_CFSR = CFSR_DACCVIOL | CFSR_MMARVALID;
        rtos_panic(RTOS_PANIC_STACK_OVERFLOW, rtos_kernel_taskId(rtos_kernel_current()), pFrame[6]);
    }
#endif

#if PORT_CFG_BLACKBOX
    BB_STORE(2, cause);                           /* the record, read at the next boot if this one does not get the report out */
#endif
#if RTOS_PORT_AMP  &&  PORT_IS_AMP_CORE1
    /* No console on this core: the report goes into the shared window for core 0
       (hal/amp.h, amp_coreFault), and this core stops. */
    {
        amp_fault_t * const pF = amp_faultSlot();
        pF->core = rtos_port_coreId(); pF->cause = cause;
        pF->pc = pFrame[6]; pF->lr = pFrame[5]; pF->psr = pFrame[7]; pF->sp = (uint32_t)pFrame;
        pF->cfsr = SCS_CFSR; pF->hfsr = SCS_HFSR; pF->mmfar = SCS_MMFAR; pF->bfar = SCS_BFAR;
        pF->r[0] = pFrame[0]; pF->r[1] = pFrame[1]; pF->r[2] = pFrame[2]; pF->r[3] = pFrame[3];
        __asm__ __volatile__ ("dmb" : : : "memory");
        pF->magic = AMP_FAULT_MAGIC;
        (void)excReturn; (void)names;
        rtos_port_halt();
    }
#endif
    uart_init(uart_currentBaud());
    uart_puts("\r\nFATAL ");
    uart_puts(cause < sizeof names / sizeof *names ? names[cause] : "?");
    uart_puts(" pc=");    putHex32(pFrame[6]);
    uart_puts(" lr=");    putHex32(pFrame[5]);
    uart_puts(" psr=");   putHex32(pFrame[7]);
    uart_puts(" cfsr=");  putHex32(SCS_CFSR);
    uart_puts(" hfsr=");  putHex32(SCS_HFSR);
    uart_puts(" mmfar="); putHex32(SCS_MMFAR);
    uart_puts(" bfar=");  putHex32(SCS_BFAR);
    uart_puts(" exc=");   putHex32(excReturn);
    uart_puts(" sp=");    putHex32((uint32_t)pFrame);
#if RTOS_CFG_SMP
    /* The pointers are NULL until the kernel runs (a fault in main or in the port's
       start-up): the report must not fault itself on them. */
    {
        const rtos_tcb_t * const pCur = rtos_kernel_pCurrentOf[rtos_port_coreId()];
        const rtos_tcb_t * const pNext = rtos_kernel_pNextOf[rtos_port_coreId()];
        uart_puts(" core "); uart_putU32(rtos_port_coreId());
        uart_puts(" current=");  putHex32((uint32_t)pCur);
        uart_puts(" ctx=");      putHex32(pCur != NULL ? (uint32_t)pCur->ctx : 0u);
        uart_puts(" next=");     putHex32((uint32_t)pNext);
        uart_puts(" ctx=");      putHex32(pNext != NULL ? (uint32_t)pNext->ctx : 0u);
    }
#endif
    uart_puts(" r0..r3="); putHex32(pFrame[0]); uart_putc(' '); putHex32(pFrame[1]); uart_putc(' '); putHex32(pFrame[2]); uart_putc(' '); putHex32(pFrame[3]);
    uart_puts("\r\n");
    rtos_port_halt();
}
