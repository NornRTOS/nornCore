#ifndef RTOS_KERNEL_INCLUDED
#define RTOS_KERNEL_INCLUDED
/**
 * @file rtos_kernel.h
 * Kernel internal interface shared between rtos_kernel.c, rtos_sync.c and the port layer.
 * Not for application use.
 */

#include "rtos.h"

/*
 * Defines
 */

/** TCB flag: event wait requires all masked events. */
#define RTOS_TF_WAIT_ALL        0x01u
/** TCB flag: task is linked into the timed list. */
#define RTOS_TF_IN_TIMED_LIST   0x02u
/** TCB flag: the last blocking call ended by timeout. */
#define RTOS_TF_TIMED_OUT       0x04u
/** TCB flag: task is blocked in rtos_notifyWait or rtos_notifyTake. */
#define RTOS_TF_WAIT_NOTIFY     0x08u
/** TCB flag: the notify wait is a take, i.e. needs a non-zero value. */
#define RTOS_TF_NOTIFY_TAKE     0x10u
/** TCB flag: a notification has been received and not yet consumed. */
#define RTOS_TF_NOTIFY_PENDING  0x20u
/** Suspended by rtos_suspend: does not run until rtos_resume. */
#define RTOS_TF_SUSPENDED       0x40u
/** Made ready while suspended: becomes ready at rtos_resume. */
#define RTOS_TF_READY_PENDING   0x80u
/** rtos_evgroupWait: clear the satisfying bits in the group when woken. */
#define RTOS_TF_EVG_CLEAR       RTOS_TF_NOTIFY_TAKE   /* reused: the two never coexist */


/** Force inlining of a function on the hot path (context switch, interrupt tail), where
    a call, its register saves and the lost register allocation cost more than the code. */
#define RTOS_KERNEL_HOT_INLINE  static inline __attribute__((always_inline))


/*
 * Global type definitions
 */

/** The mutex count per task exists for the dynamic tasks (a task may not exit holding
    one) and for the slots (no rotation while holding one). */
#define RTOS_KERNEL_MUTEX_HELD      (RTOS_CFG_DYNAMIC_TASKS || RTOS_CFG_RR_SLOTS)

/** The task control block. The context field must stay first: the AVR port addresses it
    with offset 0 from assembly code. */
typedef struct rtos_tcb
{
    rtos_port_ctx_t ctx;            /**< Saved stack pointer (AVR) or context handle. */
    rtos_taskFunc_t taskFunc;       /**< Entry function, NULL if the slot is unused. */
    void *arg;                      /**< Argument passed to the entry function. */
    struct rtos_tcb *pNextTimed;    /**< Link in the sorted timed wait list. */
    rtos_taskmask_t *pWaiters;      /**< Waiter mask of the object we block on, or NULL. */
    void *pXfer;                    /**< Item buffer for direct hand-over while blocked. */
    rtos_tick_t wakeAt;             /**< Absolute tick at which a timed wait ends. */
    rtos_tick_t periodBase;         /**< Last period boundary of rtos_waitPeriodic. */
    rtos_evt_t evtPending;          /**< Events posted but not yet consumed. */
    rtos_evt_t evtWait;             /**< Events awaited, 0 if not waiting for events. */
#if RTOS_CFG_NOTIFY
    uint16_t notifyValue;           /**< Task notification value. */
#endif
#if RTOS_CFG_RUNTIME_STATS
    rtos_runtime_t runTime;         /**< Accumulated run time, RTOS_RUNTIME_HZ. */
#endif
#if RTOS_CFG_RUNTIME_STATS >= 2
    uint16_t switches;              /**< Times switched in; wraps. */
#endif
#if RTOS_CFG_STACK_CHECK
    uint8_t *pStackArea;            /**< Stack memory, for the high water mark. */
    size_t stackSize;               /**< Size of the stack memory. */
#endif
    const void *pWaitObj;           /**< Object waited on; see waitKind. */
    rtos_taskmask_t bit;            /**< 1 << prio, precomputed. */
    uint8_t prio;                   /**< Base priority = task id = array index. */
    uint8_t effPrio;                /**< Effective priority, raised by ceiling mutexes. */
    uint8_t flags;                  /**< RTOS_TF_* bits. */
    uint8_t cntOverrun;             /**< Saturating count of period overruns. */
    uint8_t waitKind;               /**< RTOS_WAIT_* while blocked, else RTOS_WAIT_NONE. */
#if RTOS_KERNEL_MUTEX_HELD
    uint8_t mutexHeld;              /**< Mutexes owned; a task may not exit with one, and (RTOS_CFG_RR_SLOTS) its slot does not rotate while it holds one. */
#endif
#if RTOS_CFG_RR_SLOTS
    uint8_t id;                     /**< Task id = index in rtos_tcbAry. prio is the slot: the id for ids up to RTOS_CFG_NUM_TASKS, the slot joined for the extra members. */
    uint8_t flags2;                 /**< RTOS_TF2_* bits (the flags byte is full). */
    uint16_t rrSlice;               /**< Ticks per turn when siblings are ready; 0: runs until it blocks. */
    uint16_t rrLeft;                /**< Ticks left of the current turn. */
    uint16_t waitSeq;               /**< Order of blocking, for FIFO among the siblings waiting on one object. */
    struct rtos_tcb *pRqNext;       /**< Ready ring of the slot (the ready members, the running one included; on SMP a running member is a ring of one of its own); NULL when not ready. */
    struct rtos_tcb *pRqPrev;
    struct rtos_tcb *pGrpNext;      /**< Group ring: every member of the slot, anchored at the primary (rtos_tcbAry[slot]). */
#if RTOS_CFG_SMP
    uint8_t runningCore;            /**< The core running this member, RTOS_NO_CORE when none does (dequeue on dispatch). */
#endif
#endif
} rtos_tcb_t;

/** RTOS_CFG_RR_SLOTS on SMP: dequeue on dispatch. A slot's ring holds the members that are
    ready and not running; its bit in the ready mask is set exactly while the ring is not
    empty. A running member is out of the ring (pRqNext points at itself) and runningCore
    says where; members of one slot run on several cores at once. On one core the running
    member stays in the ring and is its head (rr-slots plan §15). */
#define RTOS_KERNEL_RR_SMP      (RTOS_CFG_RR_SLOTS  &&  RTOS_CFG_SMP)

/** RTOS_CFG_RR_SLOTS: the turn ended while the task held a mutex; the rotation is done at
    the unlock that releases the last one. */
#define RTOS_TF2_RR_PENDING     0x01u
#define RTOS_TF2_RR_EXPIRED     0x02u   /**< SMP: the turn ended (core 0's tick, rtos_yield, the unlock of a RR_PENDING turn); this core's pick puts the task last in its ring, or defers (RR_PENDING). */

/** One past the last slot (priority): the ids of the primary tasks are below it. Equal to
    RTOS_NUM_TASKS without RTOS_CFG_NUM_EXTRA_TASKS, so that the checks against it compile
    to what they did before the option. */
#define RTOS_KERNEL_SLOTS_END       (RTOS_CFG_NUM_TASKS + 1u)

#if RTOS_CFG_RR_SLOTS
/** Per slot, the member that stands for the slot in every pick: the running member while
    one of the slot runs, otherwise the one to run next. Slot 0 is the idle task. */
extern rtos_tcb_t *rtos_kernel_slotHead[RTOS_KERNEL_SLOTS_END];
/** The TCB to run for ready bit \a s. */
# define RTOS_KERNEL_SLOT_TCB(s)    (rtos_kernel_slotHead[s])
/** True if the highest ready bit \a hi means a switch away from \a pCur: a slot above the
    current effective priority, or the current task's own slot when another member has
    been made its head (a rotation by the tick, rtos_yield or a mutex unlock). The strict
    comparison against the effective priority stays: a boosted owner at a ceiling c wins
    its tie with slot c, which the second clause (hi == prio, not effPrio) never undoes. */
# define RTOS_KERNEL_PREEMPTS(hi, pCur) \
    ((hi) > (pCur)->effPrio  ||  ((hi) == (pCur)->prio  &&  rtos_kernel_slotHead[hi] != (pCur)))
/** The bit the fast path leaves out of "a ready task other than the current one is
    boosted": the current task's own slot's, but only while it is the slot's head. After a
    rotation or a rerank the bit speaks for the new head, a sibling, which the pick must
    rank (test_rrboost phase 3). */
# define RTOS_KERNEL_OWN_BIT(pCur)  (rtos_kernel_slotHead[(pCur)->prio] == (pCur) ? (pCur)->bit : (rtos_taskmask_t)0)
/** True if \a pT is in the ready set (its slot's ring). */
# define RTOS_KERNEL_IS_READY(pT)   ((pT)->pRqNext != NULL)
/** The member of slot \a slot that has waited longest on \a pWaiters (rtos_sync.c). */
rtos_tcb_t *rtos_kernel_slotWaiter(uint8_t slot, const rtos_taskmask_t *pWaiters);
/** End the running task \a pCur's turn: on one core move the head of its slot on to the
    next ready member, if there is one, so that the next pick switches; on SMP mark the turn
    ended (RTOS_TF2_RR_EXPIRED) so that this core's pick puts \a pCur last in its ring.
    Interrupts disabled. */
void rtos_kernel_rrRotate(rtos_tcb_t *pCur);
/** True if a sibling of the running task \a pCur is ready to take its turn. */
#if RTOS_CFG_SMP
# define RTOS_KERNEL_RR_SIBLING_READY(pCur)   ((rtos_kernel_readyMask & (pCur)->bit) != 0)
#else
# define RTOS_KERNEL_RR_SIBLING_READY(pCur)   ((pCur)->pRqNext != (pCur))
#endif
/** \a pT's effective priority changed while it is in its slot's ring: put it back at its
    place by rank if it is out of place (rtos_sync.c: a mutex handed over to a waiting
    sibling and raised to the ceiling behind the head, the head lowered below the member
    after it, on SMP a running member raised while a boosted sibling holds the head). All of
    them need two members of one slot boosted at once, or a holder that blocked while
    holding, which the ceiling protocol rules out: this keeps the fallback in rank order and
    costs the hot path of a correct system nothing. Interrupts disabled. */
void rtos_kernel_rrRerank(rtos_tcb_t *pT);
#else
# define RTOS_KERNEL_SLOT_TCB(s)    (&rtos_tcbAry[s])
# define RTOS_KERNEL_PREEMPTS(hi, pCur) ((hi) > (pCur)->effPrio)
# define RTOS_KERNEL_IS_READY(pT)   (rtos_kernel_readyMask & (pT)->bit)
# define RTOS_KERNEL_OWN_BIT(pCur)  ((pCur)->bit)
#endif
/** True if \a pT is blocked on the object whose waiter mask is \a pW: with one task per
    bit the bit says so; with slots the siblings share the bit and the pointer decides. */
#if RTOS_CFG_RR_SLOTS
# define RTOS_KERNEL_WAITS_ON(pT, pW)   ((pT)->pWaiters == (pW))
#else
# define RTOS_KERNEL_WAITS_ON(pT, pW)   (*(pW) & (pT)->bit)
#endif

/** The task id of a TCB: the priority, unless RTOS_CFG_RR_SLOTS separates the two. The
    kernel names tasks by it in panics, traces, the mutex owner and the watchdog. */
#if RTOS_CFG_RR_SLOTS
# define rtos_kernel_taskId(pT)     ((pT)->id)
#else
# define rtos_kernel_taskId(pT)     ((pT)->prio)
#endif


/*
 * Global data declarations
 */

extern rtos_tcb_t rtos_tcbAry[RTOS_NUM_TASKS];
/* The running task and the one chosen to run next. C code uses them by name only, as
   values and as assignment targets, never their address: with RTOS_CFG_SMP the names are
   this core's entries of per core arrays (nornInternal/nornCore/smp_plan.md). The ports' assembly reads the
   variables directly and is per port. */
#if RTOS_CFG_SMP
extern rtos_tcb_t *rtos_kernel_pCurrentOf[RTOS_PORT_CORES];
extern rtos_tcb_t *rtos_kernel_pNextOf[RTOS_PORT_CORES];
extern volatile uint8_t rtos_kernel_needSwitchOf[RTOS_PORT_CORES];
extern rtos_tcb_t rtos_kernel_idleOf[RTOS_PORT_CORES - 1u];   /**< The idle tasks of cores 1 and up. */
extern volatile uint8_t rtos_kernel_coresUp;                   /**< Cores that reached their idle loop, core 0 included. */
# define rtos_pCurrent   (rtos_kernel_pCurrentOf[rtos_port_coreId()])
# define rtos_pNext      (rtos_kernel_pNextOf[rtos_port_coreId()])
/** rtos_pCurrent read outside a critical section. The read is two steps, the core and then
    its entry, and an interrupt between them may move the task to the other core, where
    the entry is another task's: so the steps run with interrupts masked. The lock is not
    needed, the own core's entry changes only through this core's switches. */
static inline rtos_tcb_t *rtos_kernel_current(void)
{
    rtos_tcb_t *p;
    const rtos_port_cs_t ps = rtos_port_irqMask();
    p = rtos_pCurrent;
    rtos_port_irqRestore(ps);
    return p;
}
#else
extern rtos_tcb_t *rtos_pCurrent;
extern rtos_tcb_t *rtos_pNext;
# define rtos_kernel_current()   rtos_pCurrent
#endif
extern volatile rtos_tick_t rtos_tickCount;

/** The scheduler's state bytes, in one object so that every pick addresses them from a
    single base (on the Xtensa one l32r instead of three): the ready mask (bit n set:
    task n is ready; bit 0, the idle task, always), the boosted mask (the tasks whose
    effective priority is above their own, holding a mutex with a higher ceiling; the
    ready mask is indexed by base priority, so while one of these is ready the pick must
    look at effective priorities instead of the highest ready bit), and the switch request
    set whenever a task was made ready from an ISR, evaluated by rtos_isrTail. */
typedef struct rtos_kernel_sched_t
{
    rtos_taskmask_t ready;
    rtos_taskmask_t boosted;
    volatile uint8_t needSwitch;
} rtos_kernel_sched_t;
extern rtos_kernel_sched_t rtos_kernel_sched;
#define rtos_kernel_readyMask   (rtos_kernel_sched.ready)
#define rtos_kernel_boostedMask (rtos_kernel_sched.boosted)
#if RTOS_CFG_SMP
# define rtos_needSwitch        (rtos_kernel_needSwitchOf[rtos_port_coreId()])   /* per core: each ISR tail serves its own */
#else
# define rtos_needSwitch        (rtos_kernel_sched.needSwitch)
#endif


/*
 * Global prototypes (interrupts must be disabled when calling)
 */

void rtos_kernel_makeReady(rtos_tcb_t *pT);
void rtos_kernel_schedule(void);
bool rtos_kernel_blockCurrent(rtos_tick_t timeout);

/** Block the current task on an object: records what it waits on, then blockCurrent.
    Inline: it sits on the path of every blocking call. */
static inline bool rtos_kernel_blockOn(uint8_t waitKind, const void *pWaitObj, rtos_tick_t timeout)
{
    rtos_pCurrent->waitKind = waitKind;
    rtos_pCurrent->pWaitObj = pWaitObj;
    return rtos_kernel_blockCurrent(timeout);
}

extern const uint8_t rtos_kernel_hiBitNibble[16];

/** Index of the highest set bit of a byte. Must not be called with 0. */
static inline uint8_t rtos_kernel_highestBit8(uint8_t b)
{
    return (b & 0xF0u) ? (uint8_t)(4u + rtos_kernel_hiBitNibble[b >> 4]) : rtos_kernel_hiBitNibble[b];
}

/**
 * Index of the highest set bit of a task mask, i.e. the highest priority task in it. Must
 * not be called with 0 (the ready mask always holds the idle bit). A port with a count
 * leading zeros instruction defines RTOS_PORT_HIGHEST_BIT(m) and the nibble table is not
 * used.
 */
static inline uint8_t rtos_kernel_highestBit(rtos_taskmask_t m)
{
#if defined(RTOS_PORT_HIGHEST_BIT)
    return (uint8_t)RTOS_PORT_HIGHEST_BIT(m);
#elif RTOS_CFG_NUM_TASKS + 1 > 16
    if(m & 0xFF000000ul)
        return (uint8_t)(24u + rtos_kernel_highestBit8((uint8_t)(m >> 24)));
    if(m & 0x00FF0000ul)
        return (uint8_t)(16u + rtos_kernel_highestBit8((uint8_t)(m >> 16)));
    if(m & 0x0000FF00ul)
        return (uint8_t)(8u + rtos_kernel_highestBit8((uint8_t)(m >> 8)));
    return rtos_kernel_highestBit8((uint8_t)m);
#elif RTOS_CFG_NUM_TASKS + 1 > 8
    if(m & 0xFF00u)
        return (uint8_t)(8u + rtos_kernel_highestBit8((uint8_t)(m >> 8)));
    return rtos_kernel_highestBit8((uint8_t)m);
#else
    return rtos_kernel_highestBit8((uint8_t)m);
#endif
}

/** Byte every task stack is filled with at creation; also the stack bottom canary. */
#define RTOS_STACK_FILL     0xA5u

/** Persistent panic record, placed by the port so that it survives a reset. */
typedef struct rtos_panicRecord
{
    uint32_t magic;
    rtos_panicInfo_t info;
    uint32_t check;
} rtos_panicRecord_t;
extern rtos_panicRecord_t rtos_panicRecord;
#define RTOS_PANIC_MAGIC    0x50414E43ul

/** Called by rtos_init: latch and clear the persistent record. */
void rtos_kernel_panicInit(void);

/** CPU load in percent from the idle time and the total time of an interval. idle * 100
    must not overflow the run time type (it did on the AVR beyond 42.9 M counts, 172 s of
    idle time at 16 MHz), so both are halved together until total * 100 fits: at most 7
    shifts for 32 bit counts, a bounded loop. */
static inline uint8_t rtos_kernel_loadPercent(rtos_runtime_t idle, rtos_runtime_t total)
{
    uint32_t t, i;
    if(total == 0  ||  idle >= total)
        return 0;
    /* Scale both into 32 bits with room for the factor 100: the division is then a
       32 bit one on every port (a 64 bit rtos_runtime_t would otherwise pull in the
       library's 64 bit divide, 500 bytes on the ESP32), and a percentage needs no more. */
    while(total > (rtos_runtime_t)(0xFFFFFFFFul / 100u))
    {
        total >>= 1;
        idle >>= 1;
    }
    t = (uint32_t)total;
    i = (uint32_t)idle;
    return (uint8_t)(100u - (uint8_t)((i * 100u) / t));
}

/** Ticks until the next timed wake up or software timer expiry; RTOS_FOREVER if none.
    Interrupts disabled. Used by tickless idle. */
rtos_tick_t rtos_kernel_ticksToNextWake(void);

#if RTOS_CFG_SMP  &&  RTOS_CFG_TICKLESS
/* Tickless idle with more than one core: only core 0 counts ticks, so it sleeps past the
   next tick only while every other core is idle (rtos_kernel_tickSleepAllowed, under the
   lock, from the port's rtos_port_idleSleepTicks), with the lock let go for the sleep; the
   interrupt that ends another core's idle meanwhile wakes it first and waits until the
   ticks are counted (rtos_kernel_coreWaking, from the port's interrupt entry under the
   lock), so that no core ever computes with a tick count that is behind. */
extern volatile uint8_t rtos_kernel_tickSleeping;               /**< Core 0 sleeps past the next tick. */
extern volatile uint8_t rtos_kernel_coreAwake[RTOS_PORT_CORES]; /**< Set by a core's interrupt entry, cleared by its idle loop before it sleeps. */
bool rtos_kernel_tickSleepAllowed(void);
void rtos_kernel_coreWaking(void);
#endif

/** Ticks until the first software timer expires; RTOS_FOREVER if none. */
rtos_tick_t rtos_kernel_timerTicksToNext(void);

#if RTOS_CFG_TRACE
# define RTOS_TRACE(evt, a, b)  rtos_traceHook((uint8_t)(evt), (uint32_t)(a), (uint32_t)(b))
#else
# define RTOS_TRACE(evt, a, b)  do { } while(0)
#endif

/** Idle task part of the watchdog: check the monitored tasks, kick the hardware. */
void rtos_kernel_wdtIdle(void);
/** Stop monitoring a task that exits or is reaped (RTOS_CFG_DYNAMIC_TASKS). Interrupts
    disabled. */
void rtos_kernel_wdtForget(uint8_t task);

/** A port with a hardware stack guard (RTOS_CFG_STACK_GUARD) defines this in its port.h
    to arm the guard for the task about to run; it is expanded right before every
    rtos_port_switchContext. Nothing otherwise. */
#ifndef RTOS_PORT_SWITCH_HOOK
# define RTOS_PORT_SWITCH_HOOK(pNext)   ((void)0)
#endif

/** Timer task created by rtos_start when RTOS_CFG_TIMER_TASK_PRIO is set. */
void rtos_kernel_timerTaskCreate(void);
/** Pick the highest priority waiter in a mask (must not be 0), remove it and make it
    ready; returns its TCB. */
rtos_tcb_t *rtos_kernel_releaseHighestWaiter(rtos_taskmask_t *pWaiters);
void rtos_kernel_timerTick(rtos_tick_t now);

/* Read-only views for tests and debuggers; no locking, call with interrupts disabled. */
rtos_taskmask_t rtos_kernel_getReadyMask(void);
rtos_tcb_t *rtos_kernel_getTimedHead(void);

/** Put a task control block into its initial state: unused slot (taskFunc NULL), base
    priority = effective priority = index, no events, flags, overruns, run time or
    wait. rtos_init runs it over every slot; a future reap runs it over a terminated
    task once another context runs, which is when the stack is free as well. The task
    must not be in the ready mask, the timed list or a waiter mask (a terminated task
    is in none of them; the reap is responsible, nothing is checked here), and the
    caller holds the critical section. Takes the task id, not the TCB: the id is what
    the callers have, and deriving it from the pointer is a division on the AVR. */
void rtos_kernel_tcbReset(uint8_t taskId);

/* Task start in steps, for a port that starts tasks from a frameless stub: the first
   step sets the period base and enables interrupts and returns the function to call,
   the second the argument; the third never returns (called when the function does). */
rtos_taskFunc_t rtos_kernel_taskStarting(void);
void *rtos_kernel_taskStartArg(void);
void rtos_kernel_taskExit(void) __attribute__((noreturn));

#if RTOS_CFG_DYNAMIC_TASKS
/** rtos_createTask / rtos_createTaskInSlot for rtos_startTask / rtos_startTaskInSlot, which
    filled the stack with the pattern (RTOS_CFG_STACK_CHECK) before taking the critical
    section, so that the interrupt-off window does not grow with the stack: the same
    checks, no fill. */
void rtos_kernel_createTaskPrefilled(uint8_t prio, rtos_taskFunc_t taskFunc, void *arg, uint8_t *stackArea, size_t stackSize);
# if RTOS_CFG_RR_SLOTS
void rtos_kernel_createTaskInSlotPrefilled(uint8_t taskId, uint8_t slot, uint16_t sliceTicks, rtos_taskFunc_t taskFunc, void *arg, uint8_t *stackArea, size_t stackSize);
# endif
#endif

/** Bookkeeping of the switch at the end of an interrupt (next task, stack check, trace,
    run time), out of line; the caller then calls rtos_port_switchContext itself. */
void rtos_kernel_isrPrepareSwitch(uint8_t hi);

/** Set a task's effective priority and keep rtos_kernel_boostedMask in step: the bit
    is set exactly while effPrio differs from prio. With RTOS_CFG_RR_SLOTS the bit is the
    slot's and says whether the ring's head is boosted (the pick ranks a slot by its
    head): it changes here only when \a pT is that head, elsewhere when the head changes
    (rtos_kernel.c, slotBoostHead). A running member on SMP is out of its ring, and the
    pick ranks it by its own effPrio. Interrupts disabled. */
RTOS_KERNEL_HOT_INLINE void rtos_kernel_setEffPrio(rtos_tcb_t *pT, uint8_t effPrio)
{
    pT->effPrio = effPrio;
#if RTOS_CFG_RR_SLOTS
    /* A stale head of an empty ring may equal pT: a bit set then is harmless, every reader
       masks with the ready mask, and the next member in recomputes it. */
    if(rtos_kernel_slotHead[pT->prio] == pT)
    {
        if(effPrio != pT->prio)
            rtos_kernel_boostedMask |= pT->bit;
        else
            rtos_kernel_boostedMask &= (rtos_taskmask_t)~pT->bit;
    }
#else
    if(effPrio != pT->prio)
        rtos_kernel_boostedMask |= pT->bit;
    else
        rtos_kernel_boostedMask &= (rtos_taskmask_t)~pT->bit;
#endif
}

/** The slow paths of the scheduler and the interrupt tail for the moments when a ready
    task other than the current one is boosted by a mutex ceiling (rtos_kernel_boostedMask
    & rtos_kernel_readyMask minus the current task's bit is not 0): the next task is then
    the greatest key (effective priority, boosted, base priority) among the ready tasks,
    not the highest ready bit; see ranksAbove in rtos_kernel.c and nornDocs design.md. The
    current task's own boost is handled by the fast path's comparison, so a task that
    merely holds a mutex pays nothing here. Out of line and cold, and the inline callers return
    right after calling them, so that the hot path neither pays a call nor keeps anything
    alive across one. The interrupt variant does the switch itself, one frame deeper than
    the hot path. Interrupts disabled. */
void rtos_kernel_scheduleBoosted(void) __attribute__((noinline, cold));
void rtos_kernel_isrTailBoosted(void) __attribute__((noinline, cold));
#if RTOS_CFG_SMP
/** The ISR tail of an SMP build (rtos_kernel.c): the pick for this core, a switch if needed. */
void rtos_kernel_smpIsrTail(void);
/** \a pT became ready: let the right core know (nornInternal/nornCore/smp_plan.md). Interrupts disabled. */
bool rtos_kernel_smpKick(rtos_tcb_t *pT, bool mine);
/** The tasks running on some core right now; for tests and diagnostics. */
rtos_taskmask_t rtos_kernel_getRunningMask(void);
#endif

/** Body of rtos_isrTail for a port that calls it from its own interrupt epilogue without
    another call level: the switch is called from the caller's frame, so a task switched
    out of an interrupt leaves one frame less on its stack. */
RTOS_KERNEL_HOT_INLINE void rtos_kernel_isrTailInline(void)
{
#if RTOS_CFG_SMP
    if(rtos_needSwitch)
        rtos_kernel_smpIsrTail();
#else
    if(rtos_needSwitch)
    {
        rtos_tcb_t * const pCur = rtos_pCurrent;

        rtos_needSwitch = 0;
        /* A boosted ready task other than the current one: slow path. The current
           task's own boost is in the comparison below. The boosted mask alone is
           tested first: no ceiling held anywhere is the common case (scheduleInline
           explains). */
        if(rtos_kernel_boostedMask != 0
           &&  (rtos_kernel_readyMask & rtos_kernel_boostedMask & (rtos_taskmask_t)~RTOS_KERNEL_OWN_BIT(pCur)) != 0)
        {
            rtos_kernel_isrTailBoosted();
            return;
        }
        {
            const uint8_t hi = rtos_kernel_highestBit(rtos_kernel_readyMask);
            if(RTOS_KERNEL_PREEMPTS(hi, pCur))
            {
                rtos_kernel_isrPrepareSwitch(hi);
                RTOS_PORT_SWITCH_HOOK(RTOS_KERNEL_SLOT_TCB(hi));
                rtos_port_switchContext();
            }
        }
    }
#endif
}

#endif  /* RTOS_KERNEL_INCLUDED */
