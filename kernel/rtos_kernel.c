/**
 * @file rtos_kernel.c
 * Scheduler, task management, system time, delays and event flags.
 *
 * Scheduling model: one task per priority, the task id is the priority, task 0 is the idle
 * task and is always ready. The scheduler keeps a bitmask of ready tasks; the running task
 * is the highest set bit unless the current task holds a ceiling mutex, in which case it
 * keeps running until a task above its effective priority becomes ready.
 *
 * Blocking model: a task blocks by clearing its own ready bit and calling schedule(). It is
 * made ready again by an event, a semaphore, a mutex hand-over or the tick ISR (timeout).
 * Timed waits sit in one list sorted by wake-up tick, so the tick ISR only inspects the head.
 *
 * All kernel functions that touch shared state run inside a port critical section. The
 * context switch itself is done by the port layer (rtos_port_switchContext), which saves
 * the callee-saved registers of the current task, stores its stack pointer in the TCB and
 * loads the next task.
 */

#include "rtos.h"
#include "rtos_assert.h"
#include "rtos_kernel.h"


/*
 * Defines
 */

/** Byte pattern written into unused stack space for rtos_getStackFree. */
#define STACK_FILL_PATTERN      RTOS_STACK_FILL


/*
 * Local prototypes
 */

static void insertTimed(rtos_tcb_t *pT);
/* Out of line on purpose: inlined into makeReady it would make every wake up pay the
   register saves of the list walk, which only a timed out or cancelled wait needs. */
static void removeTimed(rtos_tcb_t *pT) __attribute__((noinline));


/*
 * Data definitions
 */

/** All task control blocks, index = task id = priority. Element 0 is the idle task. */
rtos_tcb_t rtos_tcbAry[RTOS_NUM_TASKS];

#if RTOS_CFG_SMP
/** Per core (nornInternal/nornCore/smp_plan.md): the running task, the task to switch to, the switch request
    of the ISR tail, the idle task of every core but core 0 (whose idle is rtos_tcbAry[0]),
    and how many cores have reached their idle loop. Set up in rtos_initChecked. */
rtos_tcb_t *rtos_kernel_pCurrentOf[RTOS_PORT_CORES];
rtos_tcb_t *rtos_kernel_pNextOf[RTOS_PORT_CORES];
volatile uint8_t rtos_kernel_needSwitchOf[RTOS_PORT_CORES];
rtos_tcb_t rtos_kernel_idleOf[RTOS_PORT_CORES - 1u];
volatile uint8_t rtos_kernel_coresUp;
#else
/** The running task. Read and written by the port layer during a context switch. */
rtos_tcb_t *rtos_pCurrent = &rtos_tcbAry[RTOS_IDLE_TASK];

/** The task to switch to. Written by the kernel right before rtos_port_switchContext. */
rtos_tcb_t *rtos_pNext = &rtos_tcbAry[RTOS_IDLE_TASK];
#endif

/** Ready mask (idle always set), boosted mask, switch request; see rtos_kernel.h. */
rtos_kernel_sched_t rtos_kernel_sched = { 1u, 0, 0 };
#define _readyMask    rtos_kernel_readyMask
#define _boostedMask  rtos_kernel_boostedMask

/** Head of the list of tasks waiting with a timeout, sorted by wake-up tick. */
static rtos_tcb_t *_pTimedHead = NULL;

/** The system time. */
volatile rtos_tick_t rtos_tickCount = 0;

#if RTOS_CFG_RUNTIME_STATS
/** Run time counter value at the last context switch. */
#if RTOS_CFG_SMP
static rtos_runtime_t _lastSwitchTimeOf[RTOS_PORT_CORES];   /* each core charges its own task */
# define _lastSwitchTime    _lastSwitchTimeOf[rtos_port_coreId()]
#else
static rtos_runtime_t _lastSwitchTime = 0;
#endif
/** Reference values of the previous rtos_getCpuLoad call. */
static rtos_runtime_t _loadRefTime = 0;
static rtos_runtime_t _loadRefIdle = 0;
#endif

/** Index of the highest set bit of a nibble; 0 for 0. See rtos_kernel_highestBit. */
const uint8_t rtos_kernel_hiBitNibble[16] = {0,0,1,1,2,2,2,2,3,3,3,3,3,3,3,3};

#define highestBit(m)   rtos_kernel_highestBit(m)

#if RTOS_CFG_RR_SLOTS
rtos_tcb_t *rtos_kernel_slotHead[RTOS_KERNEL_SLOTS_END];
static uint16_t _waitSeq;                   /* stamped on every task that blocks */
static inline bool ranksAbove(const rtos_tcb_t *pA, const rtos_tcb_t *pB);

/** The slot's bit in the boosted mask follows its ring's head: set while the head is
    boosted by a mutex ceiling (rtos_kernel_setEffPrio keeps it so while the head stays).
    Called wherever the head changes. The pick ranks a slot by its head, so the bit must
    say what the head is, not what some member is: two members boosted at once and one of
    them lowered must not clear the bit the other still needs. */
static inline void slotBoostHead(const rtos_tcb_t *pHead)
{
    if(pHead->effPrio != pHead->prio)
        rtos_kernel_boostedMask |= pHead->bit;
    else
        rtos_kernel_boostedMask &= (rtos_taskmask_t)~pHead->bit;
}

/** Link \a pT into a ring before \a pAt. Before the head is the tail position. */
static inline void linkBefore(rtos_tcb_t *pT, rtos_tcb_t *pAt)
{
    rtos_tcb_t * const pPrev = pAt->pRqPrev;
    pPrev->pRqNext = pT;
    pT->pRqPrev = pPrev;
    pT->pRqNext = pAt;
    pAt->pRqPrev = pT;
}

/** Link \a pT into its slot's ring, which is not empty, by rank: last among its equals
    (\a first false) or first among them (\a first true: a preempted member keeps its
    place), that is before the first member it ranks above, or does not rank below; head
    if that member is the head. The ring is ordered by rank, FIFO among equals, so that
    the head is the member to run and the pick need not look behind it (rr-slots plan §15).
    Only a member boosted by a mutex ceiling can rank above a sibling, so the walk, O(k),
    is for those and for \a first; an unboosted member goes last without a walk (ringAdd). */
static void rankedInsert(rtos_tcb_t *pT, bool first)
{
    rtos_tcb_t ** const ppHead = &rtos_kernel_slotHead[pT->prio];
    rtos_tcb_t *pAt = *ppHead;

    do
    {
        if(first ? !ranksAbove(pAt, pT) : ranksAbove(pT, pAt))
        {
            if(pAt == *ppHead)
            {
                *ppHead = pT;
                slotBoostHead(pT);
            }
            break;
        }
        pAt = pAt->pRqNext;
    }
    while(pAt != *ppHead);
    linkBefore(pT, pAt);
}

/** Put \a pT into its slot's ring: head of the ring and the ready bit set when the ring
    was empty, else by rank (rankedInsert), where an unboosted member that is not \a first
    goes last without a walk. Interrupts disabled. */
static inline void ringAdd(rtos_tcb_t *pT, bool first)
{
    rtos_tcb_t ** const ppHead = &rtos_kernel_slotHead[pT->prio];

    if((rtos_kernel_readyMask & pT->bit) == 0)
    {
        *ppHead = pT;
        pT->pRqNext = pT;
        pT->pRqPrev = pT;
        rtos_kernel_readyMask |= pT->bit;
        slotBoostHead(pT);
    }
    else if(first  ||  pT->effPrio != pT->prio)
        rankedInsert(pT, first);        /* boosted: ahead of the members it ranks above */
    else
        linkBefore(pT, *ppHead);        /* last among its equals */
}

/** Put \a pT into the ready set: last in its slot's ring (a slot with one member is a
    ring of one), or by rank if it is boosted. A fresh turn. Interrupts disabled. */
static inline void readyAdd(rtos_tcb_t *pT)
{
    ringAdd(pT, false);
    pT->rrLeft = pT->rrSlice;
}

/** Take \a pT out of the ready set: the bit is cleared only when its ring is left empty,
    and a head that leaves hands the slot to the next member. On SMP a running member is
    not in its slot's ring: only its own ring of one is cut. Interrupts disabled. */
static inline void readyRemove(rtos_tcb_t *pT)
{
#if RTOS_CFG_SMP
    if(pT->runningCore != RTOS_NO_CORE)
    {
        pT->pRqNext = NULL;
        return;
    }
#endif
    if(pT->pRqNext == pT)
    {
        rtos_kernel_readyMask &= (rtos_taskmask_t)~pT->bit;
        rtos_kernel_boostedMask &= (rtos_taskmask_t)~pT->bit;   /* no head */
    }
    else
    {
        pT->pRqPrev->pRqNext = pT->pRqNext;
        pT->pRqNext->pRqPrev = pT->pRqPrev;
        if(rtos_kernel_slotHead[pT->prio] == pT)
        {
            rtos_kernel_slotHead[pT->prio] = pT->pRqNext;
            slotBoostHead(pT->pRqNext);
        }
    }
    pT->pRqNext = NULL;
}

/** True if a member of \a pT's slot other than \a pT waits on the same object. O(k),
    k the members of the slot (RTOS_CFG_RR_MAX_GROUP at most). */
static inline bool siblingWaitsOn(const rtos_tcb_t *pT)
{
    const rtos_tcb_t *p;
    for(p = pT->pGrpNext; p != pT; p = p->pGrpNext)
        if(p->pWaiters == pT->pWaiters)
            return true;
    return false;
}

rtos_tcb_t *rtos_kernel_slotWaiter(uint8_t slot, const rtos_taskmask_t *pWaiters)
{
    const rtos_tcb_t * const pPrim = &rtos_tcbAry[slot];
    const rtos_tcb_t *p = pPrim, *pBest = NULL;

    do
    {
        if(p->pWaiters == pWaiters
           &&  (pBest == NULL  ||  (int16_t)(p->waitSeq - pBest->waitSeq) < 0))
            pBest = p;
        p = p->pGrpNext;
    }
    while(p != pPrim);
    RTOS_ASSERT(pBest != NULL);
    return (rtos_tcb_t *)pBest;
}

void rtos_kernel_rrRerank(rtos_tcb_t *pT)
{
    rtos_tcb_t ** const ppHead = &rtos_kernel_slotHead[pT->prio];
    const bool head = *ppHead == pT;

    /* Out of place: raised behind a member it now ranks above, or lowered at the head
       below the member after it. Anything else is still in order (a ring of one too). */
    if(!ranksAbove(head ? pT->pRqNext : pT, head ? pT : pT->pRqPrev))
        return;
    pT->pRqPrev->pRqNext = pT->pRqNext;             /* out, the bit stays: siblings remain */
    pT->pRqNext->pRqPrev = pT->pRqPrev;
    if(head)
    {
        *ppHead = pT->pRqNext;
        slotBoostHead(pT->pRqNext);
    }
    rankedInsert(pT, false);                        /* lowered to its base: last, a turn given up */
}

void rtos_kernel_rrRotate(rtos_tcb_t *pCur)
{
#if RTOS_CFG_SMP
    /* The pick of this core requeues pCur last in its ring (smpPrepareSwitch), or starts
       its slice over when nothing of its slot can run here. */
    pCur->flags2 |= RTOS_TF2_RR_EXPIRED;
#else
    if(pCur->pRqNext != pCur)           /* a sibling is ready: it is next, we are last */
    {
        RTOS_ASSERT(rtos_kernel_slotHead[pCur->prio] == pCur);
        rtos_kernel_slotHead[pCur->prio] = pCur->pRqNext;
        slotBoostHead(pCur->pRqNext);
    }
    pCur->rrLeft = pCur->rrSlice;
#endif
}

/** The tick for a running task: true when its turn ends. No slice, a turn that ended
    already and waits for the unlock (rrLeft 0, RTOS_TF2_RR_PENDING: the count saturates
    there, so that it reads 0 until the rotation refills it), or no sibling ready (the turn
    starts over): false. */
static inline bool rrTurnEnds(rtos_tcb_t *pCur)
{
    if(pCur->rrSlice == 0  ||  pCur->rrLeft == 0  ||  --pCur->rrLeft != 0)
        return false;
    if(RTOS_KERNEL_RR_SIBLING_READY(pCur))
        return true;
    pCur->rrLeft = pCur->rrSlice;
    return false;
}

#if !RTOS_CFG_SMP
/** The turn of \a pCur ended: rotate, true, unless it holds a mutex. A sibling getting in
    then would contend for the mutex, which the ceiling protocol promises never happens,
    so the unlock rotates instead (RTOS_TF2_RR_PENDING): false. */
static inline bool rrTurnEnded(rtos_tcb_t *pCur)
{
    if(pCur->mutexHeld != 0)
    {
        pCur->flags2 |= RTOS_TF2_RR_PENDING;
        return false;
    }
    rtos_kernel_rrRotate(pCur);
    return true;
}
#endif

# define READY_ADD(pT)      readyAdd(pT)
# define READY_REMOVE(pT)   readyRemove(pT)
/** Clear \a pT's bit in the waiter mask it blocked on, unless a sibling still waits there. */
# define WAITER_CLEAR(pT)   do { if(!siblingWaitsOn(pT)) *(pT)->pWaiters &= (rtos_taskmask_t)~(pT)->bit; } while(0)
#else
# define READY_ADD(pT)      (_readyMask |= (pT)->bit)
# define READY_REMOVE(pT)   (_readyMask &= (rtos_taskmask_t)~(pT)->bit)
# define WAITER_CLEAR(pT)   (*(pT)->pWaiters &= (rtos_taskmask_t)~(pT)->bit)
#endif


/*
 * Function implementation
 */

/**
 * Charge the time since the last switch to the current task. Interrupts disabled.
 */
RTOS_KERNEL_HOT_INLINE void accountRunTime(void)
{
#if RTOS_CFG_RUNTIME_STATS
    const rtos_runtime_t now = rtos_port_getRunTimeCounter();
    rtos_pCurrent->runTime += now - _lastSwitchTime;
    _lastSwitchTime = now;
#endif
}

/** Bring every core's current task up to date, for a reader of the statistics: under the
    kernel lock the other cores' accounting is ours to do as well (their own happens under
    the same lock). One core: the same as accountRunTime. */
RTOS_KERNEL_HOT_INLINE void accountRunTimeAll(void)
{
#if RTOS_CFG_RUNTIME_STATS && RTOS_CFG_SMP
    const rtos_runtime_t now = rtos_port_getRunTimeCounter();
    uint8_t c;
    for(c = 0; c < RTOS_PORT_CORES; ++c)
    {
        rtos_kernel_pCurrentOf[c]->runTime += now - _lastSwitchTimeOf[c];
        _lastSwitchTimeOf[c] = now;
    }
#else
    accountRunTime();
#endif
}

/** Count the switch into \a pNext (RTOS_CFG_RUNTIME_STATS 2); nothing otherwise. */
RTOS_KERNEL_HOT_INLINE void accountSwitch(rtos_tcb_t *pNext)
{
#if RTOS_CFG_RUNTIME_STATS >= 2
    ++ pNext->switches;
#else
    (void)pNext;
#endif
}


/**
 * Stack bottom canary: the first bytes of a task's stack must still hold the fill
 * pattern. Checked for the running task before every switch and at every tick, so an
 * overflow is caught within a tick of happening instead of when the corruption bites.
 */
static inline void checkStack(const rtos_tcb_t *pT)
{
#if RTOS_CFG_STACK_CHECK >= 2
    const uint8_t * const p = pT->pStackArea;
    if(p != NULL
       &&  (p[0] != STACK_FILL_PATTERN  ||  p[1] != STACK_FILL_PATTERN
            ||  p[2] != STACK_FILL_PATTERN  ||  p[3] != STACK_FILL_PATTERN)
      )
        rtos_panic(RTOS_PANIC_STACK_OVERFLOW, rtos_kernel_taskId(pT), 0);
#else
    (void)pT;
#endif
}


/**
 * Make a blocked task ready. Interrupts must be disabled. Does not switch; the caller
 * decides when to run the scheduler (immediately in task context, at ISR exit in ISR
 * context).
 */
rtos_taskmask_t rtos_kernel_getReadyMask(void)
{
    return _readyMask;
}


rtos_tcb_t *rtos_kernel_getTimedHead(void)
{
    return _pTimedHead;
}


void rtos_kernel_makeReady(rtos_tcb_t *pT)
{
    if(pT->flags & RTOS_TF_IN_TIMED_LIST)
        removeTimed(pT);
    if(pT->pWaiters != NULL)
    {
        WAITER_CLEAR(pT);
        pT->pWaiters = NULL;
    }
    RTOS_TRACE(RTOS_TRACE_READY, rtos_kernel_taskId(pT), pT->waitKind);
#if RTOS_CFG_SUSPEND
    if(pT->flags & RTOS_TF_SUSPENDED)
    {
        /* The wake up is consumed but the task stays off the ready mask until resume. */
        pT->flags |= RTOS_TF_READY_PENDING;
        return;
    }
#endif
    READY_ADD(pT);
#if RTOS_CFG_SMP
    rtos_kernel_smpKick(pT, true);
#else
    rtos_needSwitch = 1;
#endif
}


#if !RTOS_CFG_SMP
/** Switch to \a pNext unless it is the current task. Interrupts disabled, task context. */
RTOS_KERNEL_HOT_INLINE void switchTo(rtos_tcb_t *pNext)
{
    rtos_tcb_t * const pCur = rtos_pCurrent;

    rtos_pNext = pNext;
    if(pNext != pCur)
    {
        checkStack(pCur);
        RTOS_TRACE(RTOS_TRACE_SWITCH, rtos_kernel_taskId(pCur), rtos_kernel_taskId(pNext));
        accountRunTime();
        accountSwitch(pNext);
        RTOS_PORT_SWITCH_HOOK(pNext);
        rtos_port_switchContext();
    }
}


/**
 * Pick the task to run and switch to it if it is not the current one. Interrupts must be
 * disabled. Called in task context only. A port that defines RTOS_PORT_INLINE_SCHEDULE
 * gets the body inlined into blockCurrent as well, one call level and one stack frame
 * less on every blocking call (Xtensa, where a frame is 32 bytes and a call may spill a
 * window); on the AVR the register pressure cost more than the call it saved.
 */
RTOS_KERNEL_HOT_INLINE void scheduleInline(void)
{
    rtos_tcb_t * const pCur = rtos_pCurrent;

    rtos_needSwitch = 0;

    /* The ready mask is indexed by base priority. While a task boosted by a mutex
       ceiling is ready the pick must look at effective priorities: out of line. The
       current task's own boost does not count: it is already in the comparison below
       (hi > effPrio), and it would otherwise send every scheduling decision taken
       while holding a mutex down the slow path. The test of the boosted mask alone
       comes first so that the common case, no ceiling held anywhere, pays one compare
       and no mask arithmetic (measured: it is one cycle cheaper than the plain
       ready & boosted test on the Mega). */
    if(_boostedMask != 0  &&  (_readyMask & _boostedMask & (rtos_taskmask_t)~RTOS_KERNEL_OWN_BIT(pCur)) != 0)
    {
        rtos_kernel_scheduleBoosted();
        return;
    }

    /* Switch if the current task blocked itself, or if a ready task is above the current
       task's effective priority (base priority or a mutex ceiling). */
    {
        const uint8_t hi = highestBit(_readyMask);
        if(!RTOS_KERNEL_IS_READY(pCur)  ||  RTOS_KERNEL_PREEMPTS(hi, pCur))
            switchTo(RTOS_KERNEL_SLOT_TCB(hi));
    }
}
#endif  /* !RTOS_CFG_SMP */


/**
 * The scheduling order: true if task \a pA ranks above task \a pB. Tasks are ordered by
 * the key (effPrio, boosted, prio), compared lexicographically, where boosted means that
 * the effective priority differs from the base priority, i.e. the task holds a mutex
 * with a ceiling above its own priority. The highest effective priority wins; at an
 * equal effective priority c a boosted owner ranks above the task whose base priority is
 * c (that task is a user of the mutex and would block on it, which the ceiling protocol
 * promises never happens), and two boosted tasks at one ceiling rank by base priority.
 * The base priority is unique per slot and only a slot's head is ever a candidate, so
 * the order is total among the candidates and no two of them ever tie.
 *   Only the slow paths use this: the fast path is taken when no ready task but possibly
 * the current one is boosted, and there "highest ready bit above the current effective
 * priority" is the same order (a boosted current task wins its tie with the task at the
 * ceiling, which the strict comparison gives for free).
 */
static inline bool ranksAbove(const rtos_tcb_t *pA, const rtos_tcb_t *pB)
{
    if(pA->effPrio != pB->effPrio)
        return pA->effPrio > pB->effPrio;
    {
        const bool aBoosted = pA->effPrio != pA->prio;
        const bool bBoosted = pB->effPrio != pB->prio;
        if(aBoosted != bBoosted)
            return aBoosted;
    }
    return pA->prio > pB->prio;
}


#if RTOS_CFG_SMP

/* ---- SMP scheduling (nornInternal/nornCore/smp_plan.md, step 4) ------------------------------------------
 * The N highest ranked ready tasks run on the N cores. _runningMask says which tasks run
 * on some core (never an idle task's bit); a core picks the best of the ready tasks nobody
 * runs and its own current task, and takes its idle task when there is none. A wake-up
 * goes to the core whose current task ranks lowest, through an IPI when that is another
 * core: its ISR tail runs the same pick, and a core that switches offers what is left to
 * the others (offerRest). Everything here runs under the kernel lock, so the view of the
 * other cores' current tasks is consistent and a task is never picked by two cores. With
 * RTOS_CFG_RR_SLOTS there is no running mask: a slot's ring holds its members that are
 * ready and not running, its bit is set while the ring is not empty, a dispatched member
 * leaves the ring and a preempted one goes back (rtos_kernel.h, RTOS_KERNEL_RR_SMP). */

#if !RTOS_CFG_RR_SLOTS
static rtos_taskmask_t _runningMask;
#endif
static bool _smpStarted;                    /* rtos_start has run: scheduling may switch */

#if RTOS_CFG_SMP_AFFINITY
/** Bit t of _allowedOn[c]: task t may run on core c. All set at start. Per core and not
    per task so that the pick is one AND. */
static rtos_taskmask_t _allowedOn[RTOS_PORT_CORES];
# define ALLOWED_ON(core, pT)   ((_allowedOn[core] & (pT)->bit) != 0)
#else
# define ALLOWED_ON(core, pT)   true
#endif

static inline rtos_tcb_t *idleOf(uint8_t core)
{
    return core == 0 ? &rtos_tcbAry[RTOS_IDLE_TASK] : &rtos_kernel_idleOf[core - 1u];
}

/** The core that runs \a pT, RTOS_NO_CORE if none does. Under the kernel lock. */
static uint8_t smpCoreOf(const rtos_tcb_t *pT)
{
    uint8_t c;
    for(c = 0; c < RTOS_PORT_CORES; ++c)
        if(rtos_kernel_pCurrentOf[c] == pT)
            return c;
    return RTOS_NO_CORE;
}

/** The core whose current task ranks lowest among those task \a pT may run on; cores in
    idle rank below every task, ties go to the lower core number. \a skip is a mask of the
    cores left out (0 excludes none). RTOS_PORT_CORES if no core qualifies. */
static uint8_t lowestCore(const rtos_tcb_t *pT, uint8_t skip)
{
    uint8_t c, low = RTOS_PORT_CORES;
    for(c = 0; c < RTOS_PORT_CORES; ++c)
        if((skip & (1u << c)) == 0  &&  ALLOWED_ON(c, pT)
           &&  (low == RTOS_PORT_CORES
                ||  ranksAbove(rtos_kernel_pCurrentOf[low], rtos_kernel_pCurrentOf[c])))
            low = c;
    (void)pT;
    return low;
}

/** Task \a pT is ready and runs nowhere: if it ranks above the lowest core's current task,
    that core must reschedule: this core through its switch request (the ISR tail or the
    schedule that follows in task context), another through an IPI. With \a mine false this
    core is not a candidate (it is about to run something better than \a pT). With
    RTOS_CFG_RR_SLOTS what is offered is the head of \a pT's slot, whichever member the
    caller names. True if a core was told. */
bool rtos_kernel_smpKick(rtos_tcb_t *pT, bool mine)
{
    const uint8_t me = rtos_port_coreId();
    uint8_t low;

#if RTOS_CFG_RR_SLOTS
    pT = RTOS_KERNEL_SLOT_TCB(pT->prio);
#endif
    low = lowestCore(pT, (uint8_t)(mine ? 0u : (1u << me)));
    if(low == RTOS_PORT_CORES  ||  !ranksAbove(pT, rtos_kernel_pCurrentOf[low]))
        return false;
    if(low == me)
        rtos_needSwitch |= 1;           /* keeps an IPI's mark (rtos_port_ipiHandler) */
    else
        rtos_port_ipi(low);
    return true;
}

/** The best (ranksAbove) of the tasks in \a cand, not 0: the highest bit's, unless a
    boosted one ranks above it. With RTOS_CFG_RR_SLOTS a bit's task is its slot's head. */
static rtos_tcb_t *bestOf(rtos_taskmask_t cand)
{
    rtos_tcb_t *pBest = RTOS_KERNEL_SLOT_TCB(highestBit(cand));
    rtos_taskmask_t boosted = cand & _boostedMask;
    while(boosted != 0)
    {
        rtos_tcb_t * const pT = RTOS_KERNEL_SLOT_TCB(highestBit(boosted));
        if(ranksAbove(pT, pBest))
            pBest = pT;
        boosted &= (rtos_taskmask_t)~pT->bit;
    }
    return pBest;
}

/** Offer the ready tasks nobody runs, \a rest, to the other cores, best first, each to the
    lowest core not yet told (its pick takes the best it may run there). Several wake-ups
    at once all name the lowest core, whose one pick takes one task: this hands the others
    on, to other cores. A task no core may take (affinity, rank) does not stop the ones
    behind it. Called by a core about to switch, and by a core an IPI told to pick that
    found nothing to switch to (the state moved on since the kick: the task meant for it
    may fit another core).

    With RTOS_CFG_RR_SLOTS a slot's queued members are offered one by one, each to a core
    of its own, in the global rank order the picks use: a cursor per slot names the slot's
    next member, and each round offers the best cursor member of all the slots left. A
    cursor moves only when an offer out of its slot was sent, and every offer sent takes a
    core, so at most RTOS_PORT_CORES - 1 slots have a cursor off their head at once: those
    are kept in a small table of (slot, member), the others' cursor is the head. The ring is
    in rank order, so the cursor of a slot whose head is not boosted ranks at the slot's
    base, and only the slots in the boosted mask need a comparison. A member that fits no
    core ends its slot: those behind it rank no higher and share its affinity. A slot never
    costs more IPIs than it has members queued, and nothing here walks a ring. */
#if RTOS_CFG_RR_SLOTS
typedef struct { uint8_t slot; rtos_tcb_t *pMember; } cursor_t;

/** The cursor of slot \a s: its entry in \a cur, or the head. */
static rtos_tcb_t *cursorOf(const cursor_t *cur, uint8_t n, uint8_t s)
{
    while(n-- > 0)
        if(cur[n].slot == s)
            return cur[n].pMember;
    return rtos_kernel_slotHead[s];
}

static void offerRest(rtos_taskmask_t rest)
{
    const uint8_t all = (uint8_t)((1u << RTOS_PORT_CORES) - 1u);
    uint8_t skip = (uint8_t)(1u << rtos_port_coreId());
    cursor_t cur[RTOS_PORT_CORES - 1u];
    uint8_t nCur = 0;

    while(rest != 0  &&  skip != all)
    {
        uint8_t s = highestBit(rest);
        rtos_tcb_t *pBest = cursorOf(cur, nCur, s);
        rtos_taskmask_t boosted = rest & _boostedMask;
        uint8_t low;

        while(boosted != 0)
        {
            const uint8_t b = highestBit(boosted);
            rtos_tcb_t * const pT = cursorOf(cur, nCur, b);
            if(ranksAbove(pT, pBest))
            {
                pBest = pT;
                s = b;
            }
            boosted &= (rtos_taskmask_t)~pT->bit;
        }
        low = lowestCore(pBest, skip);
        if(low == RTOS_PORT_CORES  ||  !ranksAbove(pBest, rtos_kernel_pCurrentOf[low]))
            rest &= (rtos_taskmask_t)~pBest->bit;   /* nothing behind it in the slot fits either */
        else
        {
            rtos_port_ipi(low);
            skip |= (uint8_t)(1u << low);
            if(pBest->pRqNext == rtos_kernel_slotHead[s])
                rest &= (rtos_taskmask_t)~pBest->bit;   /* the slot's last queued member */
            else
            {
                uint8_t i;              /* the cursor on: its entry, or a new one */
                for(i = 0; i < nCur  &&  cur[i].slot != s; ++i)
                    ;
                if(i == nCur)
                {
                    RTOS_ASSERT(nCur < RTOS_PORT_CORES - 1u);   /* one entry per core told */
                    cur[nCur++].slot = s;
                }
                cur[i].pMember = pBest->pRqNext;
            }
        }
    }
}
#else
static void offerRest(rtos_taskmask_t rest)
{
    const uint8_t all = (uint8_t)((1u << RTOS_PORT_CORES) - 1u);
    uint8_t skip = (uint8_t)(1u << rtos_port_coreId());

    while(rest != 0  &&  skip != all)
    {
        rtos_tcb_t * const pT = bestOf(rest);
        const uint8_t low = lowestCore(pT, skip);
        if(low != RTOS_PORT_CORES  &&  ranksAbove(pT, rtos_kernel_pCurrentOf[low]))
        {
            rtos_port_ipi(low);
            skip |= (uint8_t)(1u << low);
        }
        rest &= (rtos_taskmask_t)~pT->bit;
    }
}
#endif

#if RTOS_CFG_RR_SLOTS
# define SMP_REST()     (_readyMask & (rtos_taskmask_t)~(rtos_taskmask_t)1u)     /* the rings' heads */
#else
# define SMP_REST()     (_readyMask & (rtos_taskmask_t)~_runningMask & (rtos_taskmask_t)~(rtos_taskmask_t)1u)
#endif

#if RTOS_CFG_RR_SLOTS

/** The task this core should run now (dequeue on dispatch, RTOS_KERNEL_RR_SMP): the best
    (ranksAbove) head among the slots with a queued member this core may run, unless this
    core's current task is still runnable here and ranks no lower; a current task whose
    turn ended (RTOS_TF2_RR_EXPIRED) loses the tie with its own slot's head, unless it
    holds a mutex, when the turn ends at the unlock (RTOS_TF2_RR_PENDING). This core's
    idle if none. */
static rtos_tcb_t *smpPick(void)
{
    rtos_tcb_t * const pCur = rtos_pCurrent;
    const uint8_t me = rtos_port_coreId();
    rtos_taskmask_t cand = _readyMask & (rtos_taskmask_t)~(rtos_taskmask_t)1u;
    rtos_tcb_t *pBest = NULL;
    bool expired = false;

    if((pCur->flags2 & RTOS_TF2_RR_EXPIRED) != 0)
    {
        if(pCur->mutexHeld != 0)
        {
            pCur->flags2 = (uint8_t)((pCur->flags2 & ~RTOS_TF2_RR_EXPIRED) | RTOS_TF2_RR_PENDING);
        }
        else
            expired = true;             /* smpPrepareSwitch requeues it last and clears the flag */
    }
#if RTOS_CFG_SMP_AFFINITY
    cand &= _allowedOn[me];
#endif
    if(cand != 0)
        pBest = bestOf(cand);
    if(pCur->prio != RTOS_IDLE_TASK  &&  RTOS_KERNEL_IS_READY(pCur)  &&  ALLOWED_ON(me, pCur)
       &&  (pBest == NULL  ||  (!ranksAbove(pBest, pCur)  &&  !(expired  &&  pBest->prio == pCur->prio))))
    {
        if(expired)
        {
            /* Nothing of its slot to turn to here: the turn starts over. */
            pCur->flags2 &= (uint8_t)~RTOS_TF2_RR_EXPIRED;
            pCur->rrLeft = pCur->rrSlice;
        }
        return pCur;
    }
    return pBest != NULL ? pBest : idleOf(me);
}

/** Account the switch from the current task to \a pNext on this core: \a pNext leaves
    its slot's ring and runs here; the current task, if still runnable, goes back into its
    ring, last when its turn ended, else first among its equals with the rest of its turn,
    and the heads of the rings that are not empty are offered to the other cores, best
    first (offerRest): another core may run a sibling of \a pNext beside it. Interrupts
    disabled; the caller switches right after. */
static void smpPrepareSwitch(rtos_tcb_t *pNext)
{
    rtos_tcb_t * const pCur = rtos_pCurrent;
    const uint8_t me = rtos_port_coreId();

    rtos_pNext = pNext;
    checkStack(pCur);
    RTOS_TRACE(RTOS_TRACE_SWITCH, rtos_kernel_taskId(pCur), rtos_kernel_taskId(pNext));
    accountRunTime();
    accountSwitch(pNext);
    if(pNext->prio != RTOS_IDLE_TASK)
    {
        readyRemove(pNext);
        pNext->pRqNext = pNext;         /* a running member: a ring of one of its own */
        pNext->pRqPrev = pNext;
        pNext->runningCore = me;
    }
    pCur->runningCore = RTOS_NO_CORE;
    if(pCur->prio != RTOS_IDLE_TASK  &&  RTOS_KERNEL_IS_READY(pCur))
    {
        const bool over = (pCur->flags2 & RTOS_TF2_RR_EXPIRED) != 0;
        if(over)
            pCur->rrLeft = pCur->rrSlice;
        ringAdd(pCur, !over);
    }
    pCur->flags2 &= (uint8_t)~RTOS_TF2_RR_EXPIRED;
    offerRest(SMP_REST());
}

#else  /* !RTOS_CFG_RR_SLOTS */

/** The task this core should run now: the best (ranksAbove) of the ready tasks no core
    runs and this core's current task if it is still ready; this core's idle if none. */
static rtos_tcb_t *smpPick(void)
{
    rtos_tcb_t * const pCur = rtos_pCurrent;
    rtos_taskmask_t cand = _readyMask & (rtos_taskmask_t)~_runningMask & (rtos_taskmask_t)~(rtos_taskmask_t)1u;
    rtos_tcb_t *pBest;

    if(pCur->prio != RTOS_IDLE_TASK  &&  (_readyMask & pCur->bit) != 0)
        cand |= pCur->bit;              /* not when its affinity moved it away: filtered below */
#if RTOS_CFG_SMP_AFFINITY
    cand &= _allowedOn[rtos_port_coreId()];
#endif
    if(cand == 0)
        return idleOf(rtos_port_coreId());
    pBest = bestOf(cand);
    return pBest;
}

/** Account the switch from the current task to \a pNext on this core: the running mask,
    the statistics, and the ready tasks nobody runs, the preempted current task among them,
    are offered to the other cores (offerRest). Interrupts disabled; the caller switches
    right after. */
static void smpPrepareSwitch(rtos_tcb_t *pNext)
{
    rtos_tcb_t * const pCur = rtos_pCurrent;

    rtos_pNext = pNext;
    checkStack(pCur);
    RTOS_TRACE(RTOS_TRACE_SWITCH, rtos_kernel_taskId(pCur), rtos_kernel_taskId(pNext));
    accountRunTime();
    accountSwitch(pNext);
    _runningMask &= (rtos_taskmask_t)~pCur->bit;
    if(pNext->prio != RTOS_IDLE_TASK)
        _runningMask |= pNext->bit;
    /* The preempted task, if still ready, and whatever else is ready and runs nowhere:
       another core may be idle or lower. */
    offerRest(SMP_REST());
}

#endif  /* RTOS_CFG_RR_SLOTS */

/** Task context: run the best task for this core, switching if it is not the current. */
RTOS_KERNEL_HOT_INLINE void scheduleInline(void)
{
    rtos_tcb_t *pNext;

    rtos_needSwitch = 0;
    pNext = smpPick();
    if(pNext != rtos_pCurrent)
    {
        smpPrepareSwitch(pNext);
        RTOS_PORT_SWITCH_HOOK(pNext);
        rtos_port_switchContext();
    }
}

/** The ISR tail of an SMP build: the same pick, in the interrupt's frame. A pick an IPI
    asked for that switches nothing hands the ready tasks nobody runs on to the other cores:
    the kick was right when sent, but this core's task may have gained a ceiling since. */
void rtos_kernel_smpIsrTail(void)
{
    rtos_tcb_t *pNext;
    const bool ipi = (rtos_needSwitch & 2u) != 0;

    rtos_needSwitch = 0;
    pNext = smpPick();
    if(pNext != rtos_pCurrent)
    {
        smpPrepareSwitch(pNext);
        RTOS_PORT_SWITCH_HOOK(pNext);
        rtos_port_switchContext();
    }
    else if(ipi)
        offerRest(SMP_REST());
}

/** An IPI: another core made a task ready that should run here. The ISR tail picks it
    (2: an IPI, not this core's own request; see rtos_kernel_smpIsrTail). */
void rtos_port_ipiHandler(void)
{
    rtos_needSwitch |= 2;
}

rtos_taskmask_t rtos_kernel_getRunningMask(void)
{
#if RTOS_CFG_RR_SLOTS
    rtos_taskmask_t m = 0;              /* the slots some member of which runs */
    uint8_t c;
    for(c = 0; c < RTOS_PORT_CORES; ++c)
        if(rtos_kernel_pCurrentOf[c]->prio != RTOS_IDLE_TASK)
            m |= rtos_kernel_pCurrentOf[c]->bit;
    return m;
#else
    return _runningMask;
#endif
}


#if RTOS_CFG_SMP_AFFINITY
void rtos_setAffinity(uint8_t taskId, uint8_t coreMask)
{
    rtos_tcb_t *pT;
    uint8_t c;
    rtos_port_cs_t cs;

    RTOS_CHECK(taskId >= 1  &&  taskId < RTOS_NUM_TASKS, taskId, RTOS_NUM_TASKS);
    RTOS_CHECK(coreMask != 0  &&  (coreMask >> RTOS_PORT_CORES) == 0, coreMask, RTOS_PORT_CORES);
    pT = &rtos_tcbAry[taskId];
    cs = rtos_port_enterCritical();
    for(c = 0; c < RTOS_PORT_CORES; ++c)
    {
        if(coreMask & (1u << c))
            _allowedOn[c] |= pT->bit;
        else
            _allowedOn[c] &= (rtos_taskmask_t)~pT->bit;
    }
#if RTOS_CFG_RR_SLOTS
    /* The bit, and so the affinity, is the slot's (any member's id names it). Members
       running on a core the mask excludes must leave: that core's pick no longer finds
       them runnable there and requeues them. Queued members: a newly allowed core may be
       idle. */
    for(c = 0; c < RTOS_PORT_CORES; ++c)
        if(rtos_kernel_pCurrentOf[c]->prio == pT->prio  &&  (coreMask & (1u << c)) == 0)
        {
            if(c == rtos_port_coreId())
                rtos_kernel_schedule();
            else
                rtos_port_ipi(c);
        }
    if(_readyMask & pT->bit)
    {
        rtos_kernel_smpKick(pT, true);
        if(rtos_needSwitch  &&  _smpStarted)
            rtos_kernel_schedule();     /* the kick named this core: act on it now */
    }
#else
    if(_runningMask & pT->bit)
    {
        /* Running: on a core the mask excludes it must leave; that core's pick no longer
           finds it a candidate and offers it to the cores that may take it. */
        for(c = 0; c < RTOS_PORT_CORES; ++c)
            if(rtos_kernel_pCurrentOf[c] == pT  &&  (coreMask & (1u << c)) == 0)
            {
                if(c == rtos_port_coreId())
                    rtos_kernel_schedule();
                else
                    rtos_port_ipi(c);
            }
    }
    else if(_readyMask & pT->bit)
    {
        rtos_kernel_smpKick(pT, true);      /* ready: a newly allowed core may be idle */
        if(rtos_needSwitch  &&  _smpStarted)
            rtos_kernel_schedule();     /* the kick named this core: act on it now */
    }
#endif
    rtos_port_exitCritical(cs);
}

uint8_t rtos_getAffinity(uint8_t taskId)
{
    uint8_t c, mask = 0;
    const rtos_tcb_t *pT;

    RTOS_CHECK(taskId >= 1  &&  taskId < RTOS_NUM_TASKS, taskId, RTOS_NUM_TASKS);
    pT = &rtos_tcbAry[taskId];
    for(c = 0; c < RTOS_PORT_CORES; ++c)
        if(ALLOWED_ON(c, pT))
            mask |= (uint8_t)(1u << c);
    return mask;
}
#endif  /* RTOS_CFG_SMP_AFFINITY */

#else  /* !RTOS_CFG_SMP */

/**
 * The ready task to run while a boosted task is ready: the greatest key (ranksAbove)
 * among the highest ready bit and the ready boosted tasks. Every other ready task has
 * its base priority as effective priority and is below the highest ready bit in every
 * component of the key. Interrupts disabled. The cost is one iteration per ready boosted
 * task; nested mutexes on one task are one bit.
 */
static rtos_tcb_t *pickBoosted(void)
{
    rtos_tcb_t *pBest = RTOS_KERNEL_SLOT_TCB(highestBit(_readyMask));
    rtos_taskmask_t boosted = _readyMask & _boostedMask;

    do
    {
        rtos_tcb_t * const pT = RTOS_KERNEL_SLOT_TCB(highestBit(boosted));
        if(ranksAbove(pT, pBest))
            pBest = pT;
        boosted &= (rtos_taskmask_t)~pT->bit;
    }
    while(boosted != 0);
    return pBest;
}


void rtos_kernel_scheduleBoosted(void)
{
#if RTOS_CFG_RR_SLOTS
    /* The best candidate is another task only if it ranks above the current one, or ties
       with it as the head of its own slot after a rotation; a current task that is not
       ready is never the pick. switchTo does nothing when pNext is the current task. */
    switchTo(pickBoosted());
#else
    rtos_tcb_t * const pCur = rtos_pCurrent;
    rtos_tcb_t * const pNext = pickBoosted();

    if((_readyMask & pCur->bit) == 0  ||  ranksAbove(pNext, pCur))
        switchTo(pNext);
#endif
}


void rtos_kernel_isrTailBoosted(void)
{
    rtos_tcb_t * const pNext = pickBoosted();

#if RTOS_CFG_RR_SLOTS
    if(pNext != rtos_pCurrent)          /* as in rtos_kernel_scheduleBoosted */
#else
    if(ranksAbove(pNext, rtos_pCurrent))
#endif
    {
        rtos_kernel_isrPrepareSwitch(pNext->prio);
        RTOS_PORT_SWITCH_HOOK(pNext);
        rtos_port_switchContext();
    }
}

#endif  /* RTOS_CFG_SMP */

void rtos_kernel_schedule(void)
{
    scheduleInline();
}




/**
 * Block the current task until it is made ready again, with an optional timeout.
 * Interrupts must be disabled. Returns true if the wake-up was caused by the timeout.
 */
bool rtos_kernel_blockCurrent(rtos_tick_t timeout)
{
    rtos_tcb_t * const pCur = rtos_pCurrent;

#if RTOS_CFG_SMP
    RTOS_CHECK(pCur->prio != RTOS_IDLE_TASK, RTOS_IDLE_TASK, rtos_port_coreId());   /* idle must stay ready */
#else
    RTOS_CHECK(pCur != &rtos_tcbAry[RTOS_IDLE_TASK], RTOS_IDLE_TASK, 0);   /* idle must stay ready */
#endif

    pCur->flags &= (uint8_t)~RTOS_TF_TIMED_OUT;
    if(timeout != RTOS_FOREVER)
    {
        /* The timed list compares signed differences: half the tick range at most. */
        RTOS_CHECK(timeout <= RTOS_MAX_TIMEOUT, timeout, RTOS_MAX_TIMEOUT);
        pCur->wakeAt = rtos_tickCount + timeout;
        insertTimed(pCur);
    }
    RTOS_TRACE(RTOS_TRACE_BLOCK, rtos_kernel_taskId(pCur), pCur->waitKind);
#if RTOS_CFG_RR_SLOTS
    pCur->waitSeq = ++_waitSeq;         /* FIFO among the siblings on one object */
#endif
    READY_REMOVE(pCur);
#if defined(RTOS_PORT_INLINE_SCHEDULE)  &&  RTOS_PORT_INLINE_SCHEDULE
    scheduleInline();
#else
    rtos_kernel_schedule();
#endif

    /* We are back: someone made us ready. The waiter pointer has been cleared by
       whoever did it. */
    pCur->waitKind = RTOS_WAIT_NONE;
    pCur->pWaitObj = NULL;
    return (pCur->flags & RTOS_TF_TIMED_OUT) != 0;
}


/**
 * Insert a task into the timed list, sorted by wake-up time. Interrupts disabled.
 */
static void insertTimed(rtos_tcb_t *pT)
{
    rtos_tcb_t **ppLink = &_pTimedHead;

    while(*ppLink != NULL
          &&  (rtos_tickdiff_t)((*ppLink)->wakeAt - pT->wakeAt) <= 0
         )
    {
        ppLink = &(*ppLink)->pNextTimed;
    }
    pT->pNextTimed = *ppLink;
    *ppLink = pT;
    pT->flags |= RTOS_TF_IN_TIMED_LIST;
}


/**
 * Remove a task from the timed list. Interrupts disabled.
 */
static void removeTimed(rtos_tcb_t *pT)
{
    rtos_tcb_t **ppLink = &_pTimedHead;

    while(*ppLink != NULL  &&  *ppLink != pT)
        ppLink = &(*ppLink)->pNextTimed;

    RTOS_ASSERT(*ppLink == pT);
    *ppLink = pT->pNextTimed;
    pT->flags &= (uint8_t)~RTOS_TF_IN_TIMED_LIST;
}


/**
 * The tick. Called by the port layer from the timer ISR with interrupts disabled.
 */
void rtos_tickFromIsr(void)
{
    const rtos_tick_t now = ++rtos_tickCount;

    checkStack(rtos_pCurrent);
#if RTOS_CFG_RR_SLOTS  &&  RTOS_CFG_SMP
    {
        /* The tick runs on core 0 only (ESP32: CCOMPARE0 there, the host port alike), so
           it counts the turn of every core's running task, under the kernel lock it
           holds. Whether a turn that ended rotates is decided where the task runs, in
           that core's pick (smpPick): the task may lock a mutex before the IPI gets
           there, and a rotation decided here would then let a sibling in under it. */
        uint8_t c;
        for(c = 0; c < RTOS_PORT_CORES; ++c)
        {
            rtos_tcb_t * const pC = rtos_kernel_pCurrentOf[c];
            if(rrTurnEnds(pC))
            {
                pC->flags2 |= RTOS_TF2_RR_EXPIRED;
                if(c == rtos_port_coreId())
                    rtos_needSwitch |= 1;
                else
                    rtos_port_ipi(c);
            }
        }
    }
#elif RTOS_CFG_RR_SLOTS
    /* The running task's turn: when it ends and a sibling is ready the slot's head moves
       on and the interrupt tail switches (RTOS_KERNEL_PREEMPTS). */
    if(rrTurnEnds(rtos_pCurrent)  &&  rrTurnEnded(rtos_pCurrent))
        rtos_needSwitch = 1;
#endif

    while(_pTimedHead != NULL  &&  (rtos_tickdiff_t)(_pTimedHead->wakeAt - now) <= 0)
    {
        rtos_tcb_t * const pT = _pTimedHead;

        _pTimedHead = pT->pNextTimed;
        pT->flags = (uint8_t)((pT->flags & ~RTOS_TF_IN_TIMED_LIST) | RTOS_TF_TIMED_OUT);
        pT->evtWait = 0;
        rtos_kernel_makeReady(pT);
    }

#if RTOS_CFG_SW_TIMERS
    rtos_kernel_timerTick(now);
#endif
}


/**
 * Called by the port layer at the end of every RTOS_ISR with interrupts disabled. Switches
 * to a higher priority task if one was made ready by the ISR. The body is in
 * rtos_kernel_isrTailInline (rtos_kernel.h) for ports that want it without a call level.
 */
void rtos_isrTail(void)
{
    rtos_kernel_isrTailInline();
}

#if !RTOS_CFG_SMP
void rtos_kernel_isrPrepareSwitch(uint8_t hi)
{
    rtos_pNext = RTOS_KERNEL_SLOT_TCB(hi);
    checkStack(rtos_pCurrent);
    RTOS_TRACE(RTOS_TRACE_SWITCH, rtos_kernel_taskId(rtos_pCurrent), rtos_kernel_taskId(rtos_pNext));
    accountRunTime();
    accountSwitch(rtos_pNext);
}
#endif


/**
 * Task start, in three steps so that a port whose stack frames are expensive can run them
 * from a frameless assembly stub and give the task function the top frame of its stack
 * (port/xtensa). Interrupts are disabled on entry to the first step.
 */
rtos_taskFunc_t rtos_kernel_taskStarting(void)
{
    rtos_tcb_t * const pCur = rtos_pCurrent;

    pCur->periodBase = rtos_tickCount;
    rtos_port_enableInterrupts();
    return pCur->taskFunc;
}

void *rtos_kernel_taskStartArg(void)
{
    return rtos_kernel_current()->arg;
}

void rtos_kernel_taskExit(void)
{
    /* The task function returned. Terminate the task: off the ready mask for good, and
       marked so that rtos_getTaskInfo can tell it from a blocked task and nothing can
       make it ready again (the wait kind is what every wake-up path checks). */
    rtos_tcb_t * const pCur = rtos_kernel_current();
    (void)rtos_port_enterCritical();

    /* A mutex taken into the grave keeps its owner for ever, and a later lock waits with
       no deadlock panic (the detector follows mutex waits only). Every mutex with a
       ceiling above the task's priority shows in the effective priority. */
    RTOS_CHECK(pCur->effPrio == pCur->prio, pCur->prio, pCur->effPrio);
#if RTOS_KERNEL_MUTEX_HELD
    /* The count sees the mutex whose ceiling equals the owner's priority as well. */
    RTOS_CHECK(pCur->mutexHeld == 0, rtos_kernel_taskId(pCur), pCur->mutexHeld);
#endif

    pCur->waitKind = RTOS_WAIT_TERMINATED;
    pCur->pWaitObj = NULL;
    RTOS_TRACE(RTOS_TRACE_BLOCK, rtos_kernel_taskId(pCur), RTOS_WAIT_TERMINATED);
    READY_REMOVE(pCur);
    rtos_kernel_schedule();

    /* Never reached. */
    for(;;)
        ;
}

/**
 * First code executed in a new task's context on the ports that reach it through the
 * return address placed on the prepared stack (AVR, host).
 */
void rtos_taskTrampoline(void)
{
    const rtos_taskFunc_t f = rtos_kernel_taskStarting();
    f(rtos_kernel_taskStartArg());
    rtos_kernel_taskExit();
}


/*
 * Public API
 */

RTOS_PORT_WEAK void rtos_idleHook(void)
{
}

#if RTOS_CFG_TRACE
/** Weak default so that a kernel built with tracing links without the application
    recording anything; hal/trace.h shows the ring buffer override. */
RTOS_PORT_WEAK void rtos_traceHook(uint8_t event, uint32_t a, uint32_t b)
{
    (void)event; (void)a; (void)b;
}
#endif


/** The body of rtos_kernel_tcbReset for any TCB: \a i is the task id the TCB stands for
    (its priority and ready bit; with RTOS_CFG_RR_SLOTS an extra member, id above
    RTOS_CFG_NUM_TASKS, has no slot until rtos_createTaskInSlot gives it one). Inlined into
    its one caller, two with RTOS_CFG_SMP. */
RTOS_KERNEL_HOT_INLINE void tcbInit(rtos_tcb_t *pT, uint8_t i)
{
    pT->ctx = (rtos_port_ctx_t)0;
    pT->taskFunc = NULL;
    pT->arg = NULL;
    pT->pNextTimed = NULL;
    pT->pWaiters = NULL;
    pT->pXfer = NULL;
    pT->wakeAt = 0;
    pT->periodBase = 0;
    pT->evtPending = 0;
    pT->evtWait = 0;
#if RTOS_CFG_NOTIFY
    pT->notifyValue = 0;
#endif
#if RTOS_CFG_RUNTIME_STATS
    pT->runTime = 0;
#endif
#if RTOS_CFG_RUNTIME_STATS >= 2
    pT->switches = 0;
#endif
#if RTOS_CFG_STACK_CHECK
    pT->pStackArea = NULL;
    pT->stackSize = 0;
#endif
#if RTOS_CFG_RR_SLOTS
    pT->id = i;
    if(i > RTOS_CFG_NUM_TASKS)
        i = 0;                      /* an extra member: no slot yet, bit 0 is never picked by it */
    pT->flags2 = 0;
    pT->rrSlice = 0;
    pT->rrLeft = 0;
    pT->waitSeq = 0;
    pT->pRqNext = NULL;
    pT->pRqPrev = NULL;
    pT->pGrpNext = pT;              /* a group of one until rtos_createTaskInSlot */
#if RTOS_CFG_SMP
    pT->runningCore = RTOS_NO_CORE;
#endif
#endif
    pT->bit = (rtos_taskmask_t)1u << i;
    pT->prio = i;
    pT->effPrio = i;
    _boostedMask &= (rtos_taskmask_t)~pT->bit;
    pT->flags = 0;
    pT->cntOverrun = 0;
    pT->waitKind = RTOS_WAIT_NONE;
    pT->pWaitObj = NULL;
#if RTOS_KERNEL_MUTEX_HELD
    pT->mutexHeld = 0;
#endif
}

void rtos_kernel_tcbReset(uint8_t i)
{
#if RTOS_CFG_RR_SLOTS
    /* An extra member leaves its slot's group ring (a reap). A primary is the ring's
       anchor: reaped, it keeps the ring, so that its members go on in the slot and
       rtos_startTask puts a primary back among them; the slot's boosted bit, which
       tcbInit clears, is then the ring head's again. At rtos_init the rings are the
       zeroed memory or the rings of a previous init, consistent either way. */
    rtos_tcb_t * const pT = &rtos_tcbAry[i];
    rtos_tcb_t *pGrp = NULL;
    if(pT->pGrpNext != NULL  &&  pT->pGrpNext != pT)
    {
        if(i < RTOS_KERNEL_SLOTS_END)
            pGrp = pT->pGrpNext;
        else
        {
            rtos_tcb_t *p = pT->pGrpNext;
            while(p->pGrpNext != pT)
                p = p->pGrpNext;
            p->pGrpNext = pT->pGrpNext;
        }
    }
    tcbInit(pT, i);
    if(pGrp != NULL)
    {
        pT->pGrpNext = pGrp;
        if((rtos_kernel_readyMask & pT->bit) != 0)
            slotBoostHead(rtos_kernel_slotHead[i]);
    }
#else
    tcbInit(&rtos_tcbAry[i], i);
#endif
}


#if RTOS_CONFIG_SIGNATURE2_USED
void rtos_initChecked2(uint32_t configSignature, uint32_t configSignature2)
{
    if(configSignature2 != RTOS_CONFIG_SIGNATURE2)
        rtos_panic(RTOS_PANIC_CONFIG, configSignature2, RTOS_CONFIG_SIGNATURE2);
    rtos_initChecked(configSignature);
}
#endif


void rtos_initChecked(uint32_t configSignature)
{
    uint8_t i;

    if(configSignature != RTOS_CONFIG_SIGNATURE)
        rtos_panic(RTOS_PANIC_CONFIG, configSignature, RTOS_CONFIG_SIGNATURE);

    for(i=0; i<RTOS_NUM_TASKS; ++i)
        rtos_kernel_tcbReset(i);
    rtos_kernel_panicInit();
    _readyMask = rtos_tcbAry[RTOS_IDLE_TASK].bit;
#if RTOS_CFG_RR_SLOTS
    for(i=0; i<RTOS_KERNEL_SLOTS_END; ++i)
        rtos_kernel_slotHead[i] = &rtos_tcbAry[i];
    rtos_tcbAry[RTOS_IDLE_TASK].pRqNext = &rtos_tcbAry[RTOS_IDLE_TASK];   /* idle: a ring of one, always ready */
    rtos_tcbAry[RTOS_IDLE_TASK].pRqPrev = &rtos_tcbAry[RTOS_IDLE_TASK];
    _waitSeq = 0;
#endif
    _boostedMask = 0;
    _pTimedHead = NULL;
    rtos_tickCount = 0;
#if RTOS_CFG_SMP
    {
        uint8_t c;
        rtos_kernel_pCurrentOf[0] = &rtos_tcbAry[RTOS_IDLE_TASK];
        for(c = 1; c < RTOS_PORT_CORES; ++c)
        {
            tcbInit(&rtos_kernel_idleOf[c - 1u], RTOS_IDLE_TASK);   /* prio 0, bit 0, like core 0's */
            rtos_kernel_pCurrentOf[c] = &rtos_kernel_idleOf[c - 1u];
        }
        for(c = 0; c < RTOS_PORT_CORES; ++c)
        {
            rtos_kernel_pNextOf[c] = rtos_kernel_pCurrentOf[c];
            rtos_kernel_needSwitchOf[c] = 0;
        }
        rtos_kernel_coresUp = 0;
#if !RTOS_CFG_RR_SLOTS
        _runningMask = 0;
#endif
        _smpStarted = false;
#if RTOS_CFG_SMP_AFFINITY
        for(c = 0; c < RTOS_PORT_CORES; ++c)
            _allowedOn[c] = (rtos_taskmask_t)~(rtos_taskmask_t)0;
#endif
    }
#else
    rtos_needSwitch = 0;
    rtos_pCurrent = &rtos_tcbAry[RTOS_IDLE_TASK];
    rtos_pNext = rtos_pCurrent;
#endif
}


/** The body of rtos_createTask once the TCB is chosen: the stack, the context, the ready
    set. Inlined into its one caller, two with RTOS_CFG_RR_SLOTS. */
/** \a fill: write the stack pattern (RTOS_CFG_STACK_CHECK); false when the caller filled
    the area already, outside its critical section (rtos_startTask), so that the
    interrupt-off window does not grow with the stack. */
RTOS_KERNEL_HOT_INLINE void taskSetup( rtos_tcb_t *pT
                                     , rtos_taskFunc_t taskFunc
                                     , void *arg
                                     , uint8_t *stackArea
                                     , size_t stackSize
                                     , bool fill
                                     )
{
    /* Trim the area to the alignment the port's ABI requires for stack frames. */
    {
        const size_t misalign = (size_t)((uintptr_t)stackArea % RTOS_PORT_STACK_ALIGN);
        if(misalign != 0)
        {
            const size_t skip = RTOS_PORT_STACK_ALIGN - misalign;
            RTOS_CHECK(stackSize > skip, stackSize, skip);
            stackArea += skip;
            stackSize -= skip;
        }
        stackSize -= stackSize % RTOS_PORT_STACK_ALIGN;
    }
    RTOS_CHECK(stackSize >= RTOS_PORT_MIN_STACK, stackSize, RTOS_PORT_MIN_STACK);

    pT->taskFunc = taskFunc;
    pT->arg = arg;
#if RTOS_CFG_STACK_CHECK
    pT->pStackArea = stackArea;
    pT->stackSize = stackSize;
    if(fill)
    {
        size_t i;
        for(i=0; i<stackSize; ++i)
            stackArea[i] = STACK_FILL_PATTERN;
    }
#else
    (void)fill;
#endif
    pT->ctx = rtos_port_initStack(stackArea, stackSize, rtos_taskTrampoline);
    READY_ADD(pT);
#if RTOS_CFG_SMP
    /* Created while the system runs (rtos_startTask, rtos_startTaskInSlot): like a wake-up,
       the new task is offered to the core that ranks lowest, through an IPI when that is
       another core; the caller's schedule serves this core only, and if it does not switch,
       nothing else would tell a free core until the next switch anywhere. Before rtos_start
       every core picks for itself. */
    if(_smpStarted)
        rtos_kernel_smpKick(pT, true);
#endif
}


RTOS_KERNEL_HOT_INLINE void createTaskImpl( uint8_t prio
                                          , rtos_taskFunc_t taskFunc
                                          , void *arg
                                          , uint8_t *stackArea
                                          , size_t stackSize
                                          , bool fill
                                          )
{
    rtos_tcb_t *pT;

    /* The primary task of a slot: id = priority. An extra member (RTOS_CFG_RR_SLOTS) is
       created with rtos_createTaskInSlot, never here, so the id stays within the slots. */
    RTOS_CHECK(prio >= 1  &&  prio < RTOS_KERNEL_SLOTS_END, prio, RTOS_KERNEL_SLOTS_END);
    RTOS_CHECK(taskFunc != NULL  &&  stackArea != NULL, (uintptr_t)taskFunc, (uintptr_t)stackArea);
    pT = &rtos_tcbAry[prio];
    RTOS_CHECK(pT->taskFunc == NULL, prio, 0);          /* the slot is in use */
    taskSetup(pT, taskFunc, arg, stackArea, stackSize, fill);
}

void rtos_createTask( uint8_t prio
                    , rtos_taskFunc_t taskFunc
                    , void *arg
                    , uint8_t *stackArea
                    , size_t stackSize
                    )
{
    createTaskImpl(prio, taskFunc, arg, stackArea, stackSize, true);
}

#if RTOS_CFG_DYNAMIC_TASKS
void rtos_kernel_createTaskPrefilled( uint8_t prio
                                    , rtos_taskFunc_t taskFunc
                                    , void *arg
                                    , uint8_t *stackArea
                                    , size_t stackSize
                                    )
{
    createTaskImpl(prio, taskFunc, arg, stackArea, stackSize, false);
}
#endif

#if RTOS_CFG_RR_SLOTS
RTOS_KERNEL_HOT_INLINE void createTaskInSlotImpl( uint8_t taskId
                                                , uint8_t slot
                                                , uint16_t sliceTicks
                                                , rtos_taskFunc_t taskFunc
                                                , void *arg
                                                , uint8_t *stackArea
                                                , size_t stackSize
                                                , bool fill
                                                )
{
    rtos_tcb_t *pT, *pPrim;
    uint8_t members = 1;

    RTOS_CHECK(taskId >= RTOS_KERNEL_SLOTS_END  &&  taskId < RTOS_NUM_TASKS, taskId, RTOS_NUM_TASKS);
    RTOS_CHECK(slot >= 1  &&  slot < RTOS_KERNEL_SLOTS_END, slot, RTOS_KERNEL_SLOTS_END);
    RTOS_CHECK(taskFunc != NULL  &&  stackArea != NULL, (uintptr_t)taskFunc, (uintptr_t)stackArea);
    pT = &rtos_tcbAry[taskId];
    RTOS_CHECK(pT->taskFunc == NULL, taskId, 0);        /* the id is in use */
    pPrim = &rtos_tcbAry[slot];
    {
        const rtos_tcb_t *p;
        for(p = pPrim->pGrpNext; p != pPrim; p = p->pGrpNext)
            ++ members;
    }
    RTOS_CHECK(members < RTOS_CFG_RR_MAX_GROUP, slot, members);   /* the group is full */

    pT->prio = slot;
    pT->effPrio = slot;
    pT->bit = pPrim->bit;
    pT->rrSlice = sliceTicks;
    pT->pGrpNext = pPrim->pGrpNext;     /* into the group, right after the primary */
    pPrim->pGrpNext = pT;
    taskSetup(pT, taskFunc, arg, stackArea, stackSize, fill);
}

void rtos_createTaskInSlot( uint8_t taskId
                          , uint8_t slot
                          , uint16_t sliceTicks
                          , rtos_taskFunc_t taskFunc
                          , void *arg
                          , uint8_t *stackArea
                          , size_t stackSize
                          )
{
    createTaskInSlotImpl(taskId, slot, sliceTicks, taskFunc, arg, stackArea, stackSize, true);
}

#if RTOS_CFG_DYNAMIC_TASKS
void rtos_kernel_createTaskInSlotPrefilled( uint8_t taskId
                                          , uint8_t slot
                                          , uint16_t sliceTicks
                                          , rtos_taskFunc_t taskFunc
                                          , void *arg
                                          , uint8_t *stackArea
                                          , size_t stackSize
                                          )
{
    createTaskInSlotImpl(taskId, slot, sliceTicks, taskFunc, arg, stackArea, stackSize, false);
}
#endif


void rtos_setTimeSlice(uint8_t taskId, uint16_t sliceTicks)
{
    rtos_tcb_t *pT;
    const rtos_port_cs_t cs = rtos_port_enterCritical();

    RTOS_CHECK(taskId >= 1  &&  taskId < RTOS_NUM_TASKS, taskId, RTOS_NUM_TASKS);
    pT = &rtos_tcbAry[taskId];
    pT->rrSlice = sliceTicks;
    pT->rrLeft = sliceTicks;            /* a fresh turn from here */
    rtos_port_exitCritical(cs);
}


void rtos_yield(void)
{
    const rtos_port_cs_t cs = rtos_port_enterCritical();
    rtos_tcb_t * const pCur = rtos_pCurrent;

    /* Nothing to yield to below the idle task, and not while holding a mutex (the tick
       does not rotate then either; the turn ends at the unlock). */
    if(pCur->prio != RTOS_IDLE_TASK  &&  pCur->mutexHeld == 0  &&  RTOS_KERNEL_RR_SIBLING_READY(pCur))
    {
        rtos_kernel_rrRotate(pCur);
        rtos_kernel_schedule();
    }
    rtos_port_exitCritical(cs);
}
#endif  /* RTOS_CFG_RR_SLOTS */


#if RTOS_CFG_STACK_CHECK  &&  RTOS_CFG_STACK_WARN
RTOS_PORT_WEAK void rtos_stackWarnHook(uint8_t task, size_t stackFree)
{
    (void)task;
    (void)stackFree;
}

/** One task per idle loop: read its high water mark, warn once when the margin is gone. */
static void stackMonitorIdle(void)
{
    static uint8_t next = 1;
    static rtos_taskmask_t warned = 0;
    const uint8_t task = next;

    next = (uint8_t)(next + 1u >= RTOS_NUM_TASKS ? 1u : next + 1u);
    if(rtos_tcbAry[task].taskFunc != NULL  &&  (warned & rtos_tcbAry[task].bit) == 0)
    {
        const size_t free = rtos_getStackFree(task);
        if(free < RTOS_PORT_STACK_WARN)
        {
            warned |= rtos_tcbAry[task].bit;
            rtos_stackWarnHook(task, free);
        }
    }
}
#endif


#if RTOS_CFG_SMP
/** The idle loop of every core but core 0: this core's idle task is its current task
    from rtos_initChecked, and the port adopts the core's own context at the first switch
    away. Nothing but sleeping until an interrupt (an IPI from step 4 on) wakes it; the
    application's idle hook and the monitors run on core 0 only, so that what they drive
    (simulated time in the host tests) stays in one place. */
static void secondaryIdle(void)
{
    (void)rtos_port_enterCritical();
#if RTOS_CFG_RUNTIME_STATS
    _lastSwitchTime = rtos_port_getRunTimeCounter();
#endif
    ++ rtos_kernel_coresUp;
    /* A task ready before this core came up and allowed only here (affinity) has nobody
       to kick for it: this core looks once itself, and runs it if it is the best. */
    rtos_kernel_schedule();
    rtos_port_enableInterrupts();
    for(;;)
    {
#if RTOS_CFG_TICKLESS
        rtos_kernel_coreAwake[rtos_port_coreId()] = 0;  /* idle: core 0 may sleep past the next tick */
#endif
        rtos_port_idleSleep();
    }
}

#if RTOS_CFG_TICKLESS
volatile uint8_t rtos_kernel_tickSleeping;
volatile uint8_t rtos_kernel_coreAwake[RTOS_PORT_CORES];

bool rtos_kernel_tickSleepAllowed(void)
{
    uint8_t c;
    for(c = 1; c < RTOS_PORT_CORES; ++c)
        if(rtos_kernel_pCurrentOf[c] != idleOf(c)  ||  rtos_kernel_coreAwake[c])
            return false;
    return true;
}

/* The awake mark closes the window between this interrupt and the task it may switch
   to: core 0 must not start a long sleep meanwhile. The wait spins masked without the
   lock, which core 0 needs to count, and answers a stall request there (rtos_port_spinHook). */
void rtos_kernel_coreWaking(void)
{
    rtos_kernel_coreAwake[rtos_port_coreId()] = 1u;
    if(rtos_kernel_tickSleeping)
    {
        rtos_port_ipi(0);
        rtos_port_lockRelease();
        while(rtos_kernel_tickSleeping)
            rtos_port_spinHook();
        rtos_port_lockAcquire();
    }
}
#endif  /* RTOS_CFG_TICKLESS */
#endif


void rtos_start(void)
{
#if RTOS_CFG_TIMER_TASK_PRIO > 0
    rtos_kernel_timerTaskCreate();
#endif
    rtos_port_startTimer();
    (void)rtos_port_enterCritical();
#if RTOS_CFG_RUNTIME_STATS
    _lastSwitchTime = rtos_port_getRunTimeCounter();
    _loadRefTime = _lastSwitchTime;
    _loadRefIdle = 0;
#endif
#if RTOS_CFG_SMP
    {
        uint8_t c;
        ++ rtos_kernel_coresUp;                          /* core 0 */
        _smpStarted = true;
        for(c = 1; c < RTOS_PORT_CORES; ++c)
            rtos_port_startCore(c, secondaryIdle);
    }
#endif
    rtos_kernel_schedule();
    rtos_port_enableInterrupts();

    /* From here on this context is the idle task. */
    for(;;)
    {
#ifdef RTOS_CFG_IDLE_HOOK
        RTOS_CFG_IDLE_HOOK();
#else
        rtos_idleHook();
#endif
#if RTOS_CFG_WATCHDOG
        rtos_kernel_wdtIdle();
#endif
#if RTOS_CFG_STACK_CHECK  &&  RTOS_CFG_STACK_WARN
        stackMonitorIdle();
#endif
#if RTOS_CFG_TICKLESS
        rtos_port_idleSleepTicks(rtos_kernel_ticksToNextWake());
#elif RTOS_CFG_IDLE_SLEEP
        rtos_port_idleSleep();
#endif
    }
}


rtos_tick_t rtos_getTick(void)
{
#if RTOS_CFG_SMP  &&  RTOS_CFG_TICK_BITS == 32
    /* One aligned 32 bit word: the read is atomic on every SMP port, and the kernel lock
       would cost about a hundred cycles for it (nornInternal/nornCore/measurements/step16-lock.md). */
    return rtos_tickCount;
#else
    rtos_tick_t t;
    const rtos_port_cs_t cs = rtos_port_enterCritical();
    t = rtos_tickCount;
    rtos_port_exitCritical(cs);
    return t;
#endif
}


void rtos_delay(rtos_tick_t ticks)
{
    const rtos_port_cs_t cs = rtos_port_enterCritical();

    if(ticks == RTOS_FOREVER)
        (void)rtos_kernel_blockOn(RTOS_WAIT_DELAY, NULL, RTOS_FOREVER);
    else
    {
        /* A wait of n ticks that does not start on a tick lasts at least n - 1 tick
           periods: hence the +1. One wait reaches at most RTOS_MAX_TIMEOUT, so a longer
           delay is a sequence of waits, each counted as RTOS_MAX_TIMEOUT - 1. This also
           keeps RTOS_FOREVER - 1 from becoming RTOS_FOREVER through the +1. */
        while(ticks >= RTOS_MAX_TIMEOUT)
        {
            (void)rtos_kernel_blockOn(RTOS_WAIT_DELAY, NULL, RTOS_MAX_TIMEOUT);
            ticks = (rtos_tick_t)(ticks - (RTOS_MAX_TIMEOUT - 1u));
        }
        (void)rtos_kernel_blockOn(RTOS_WAIT_DELAY, NULL, (rtos_tick_t)(ticks + 1u));
    }
    rtos_port_exitCritical(cs);
}


bool rtos_waitPeriodic(rtos_tick_t period)
{
    rtos_tcb_t * const pCur = rtos_kernel_current();
    bool overrun = false;
    const rtos_port_cs_t cs = rtos_port_enterCritical();

    RTOS_CHECK((rtos_tick_t)(period - 1u) < RTOS_MAX_TIMEOUT, period, RTOS_MAX_TIMEOUT);   /* 1..MAX */
    pCur->periodBase += period;
    if((rtos_tickdiff_t)(pCur->periodBase - rtos_tickCount) <= 0)
    {
        /* The boundary is already in the past: overrun. Re-base to now so that the task
           runs immediately and the next period starts from here. */
        overrun = true;
        if(pCur->cntOverrun < 0xFFu)
            ++ pCur->cntOverrun;
        pCur->periodBase = rtos_tickCount;
    }
    else
    {
        pCur->wakeAt = pCur->periodBase;
        pCur->waitKind = RTOS_WAIT_PERIODIC;
        insertTimed(pCur);
        RTOS_TRACE(RTOS_TRACE_BLOCK, rtos_kernel_taskId(pCur), RTOS_WAIT_PERIODIC);
        READY_REMOVE(pCur);
        rtos_kernel_schedule();
        pCur->waitKind = RTOS_WAIT_NONE;
    }
    rtos_port_exitCritical(cs);
    return overrun;
}


/**
 * The event condition check shared by wait and post.
 *   @return The satisfying events, or 0 if the condition is not met.
 */
static inline rtos_evt_t evtMatch(rtos_evt_t pending, rtos_evt_t mask, uint8_t flags)
{
    const rtos_evt_t got = pending & mask;

    if(flags & RTOS_TF_WAIT_ALL)
        return got == mask ? mask : 0;
    else
        return got;
}


rtos_evt_t rtos_waitEvents(rtos_evt_t mask, uint8_t opt, rtos_tick_t timeout)
{
    rtos_tcb_t * const pCur = rtos_kernel_current();
    rtos_evt_t got;
    const rtos_port_cs_t cs = rtos_port_enterCritical();

    RTOS_ASSERT(mask != 0);
    if(opt == RTOS_WAIT_ALL)
        pCur->flags |= RTOS_TF_WAIT_ALL;
    else
        pCur->flags &= (uint8_t)~RTOS_TF_WAIT_ALL;

    got = evtMatch(pCur->evtPending, mask, pCur->flags);
    if(got == 0  &&  timeout != RTOS_NO_WAIT)
    {
        pCur->evtWait = mask;
        (void)rtos_kernel_blockOn(RTOS_WAIT_EVENTS, NULL, timeout);
        pCur->evtWait = 0;
        got = evtMatch(pCur->evtPending, mask, pCur->flags);
    }
    pCur->evtPending &= (rtos_evt_t)~got;
    rtos_port_exitCritical(cs);
    return got;
}


/**
 * Post events to a task; interrupts disabled. Makes the task ready if its wait condition
 * is now met. Returns nothing; scheduling is up to the caller.
 *   The task must be waiting on its private events: evtWait is shared with the event
 * group wait (rtos_evgroup.c), where it holds the group mask and must only be matched by
 * the group's bits. waitKind tells the two apart; it is RTOS_WAIT_EVENTS only between
 * rtos_waitEvents setting evtWait and the task running again.
 */
static inline void postEventsInner(rtos_tcb_t *pT, rtos_evt_t events)
{
    pT->evtPending |= events;
    if(pT->waitKind == RTOS_WAIT_EVENTS  &&  evtMatch(pT->evtPending, pT->evtWait, pT->flags) != 0)
    {
        pT->evtWait = 0;
        rtos_kernel_makeReady(pT);
    }
}


void rtos_postEvents(uint8_t taskId, rtos_evt_t events)
{
    const rtos_port_cs_t cs = rtos_port_enterCritical();

    RTOS_CHECK(taskId >= 1  &&  taskId < RTOS_NUM_TASKS, taskId, RTOS_NUM_TASKS);
    postEventsInner(&rtos_tcbAry[taskId], events);
    rtos_kernel_schedule();
    rtos_port_exitCritical(cs);
}


void rtos_postEventsFromIsr(uint8_t taskId, rtos_evt_t events)
{
    RTOS_CHECK(taskId >= 1  &&  taskId < RTOS_NUM_TASKS, taskId, RTOS_NUM_TASKS);
    postEventsInner(&rtos_tcbAry[taskId], events);
}


void rtos_broadcastEvents(rtos_evt_t events)
{
    uint8_t i;
    const rtos_port_cs_t cs = rtos_port_enterCritical();

    for(i=1; i<RTOS_NUM_TASKS; ++i)
        if(rtos_tcbAry[i].taskFunc != NULL)
            postEventsInner(&rtos_tcbAry[i], events);
    rtos_kernel_schedule();
    rtos_port_exitCritical(cs);
}


uint8_t rtos_getCurrentTask(void)
{
    return rtos_kernel_taskId(rtos_kernel_current());
}


uint8_t rtos_getOverrunCount(uint8_t taskId, bool reset)
{
    uint8_t n;
    const rtos_port_cs_t cs = rtos_port_enterCritical();

    RTOS_CHECK(taskId < RTOS_NUM_TASKS, taskId, RTOS_NUM_TASKS);
    n = rtos_tcbAry[taskId].cntOverrun;
    if(reset)
        rtos_tcbAry[taskId].cntOverrun = 0;
    rtos_port_exitCritical(cs);
    return n;
}


size_t rtos_getStackFree(uint8_t taskId)
{
#if RTOS_CFG_STACK_CHECK
    const rtos_tcb_t *pT;
    const uint8_t *p;
    size_t n = 0;

    RTOS_CHECK(taskId < RTOS_NUM_TASKS, taskId, RTOS_NUM_TASKS);
    pT = &rtos_tcbAry[taskId];
    p = pT->pStackArea;
    if(p == NULL)
        return 0;
    while(n < pT->stackSize  &&  *p == STACK_FILL_PATTERN)
    {
        ++ p;
        ++ n;
    }
    return n;
#else
    (void)taskId;
    return 0;
#endif
}


#if RTOS_CFG_SUSPEND
void rtos_suspend(uint8_t taskId)
{
    rtos_tcb_t *pT;
    const rtos_port_cs_t cs = rtos_port_enterCritical();

    RTOS_CHECK(taskId >= 1  &&  taskId < RTOS_NUM_TASKS, taskId, RTOS_NUM_TASKS);
    pT = &rtos_tcbAry[taskId];
    if((pT->flags & RTOS_TF_SUSPENDED) == 0)
    {
        pT->flags |= RTOS_TF_SUSPENDED;
        if(RTOS_KERNEL_IS_READY(pT))
        {
            /* Was runnable: remember that, so resume makes it runnable again. */
            READY_REMOVE(pT);
            pT->flags |= RTOS_TF_READY_PENDING;
        }
        if(pT == rtos_pCurrent)
            rtos_kernel_schedule();
#if RTOS_KERNEL_RR_SMP
        else if(pT->runningCore != RTOS_NO_CORE)
            rtos_port_ipi(pT->runningCore);     /* running on another core: that core re-picks */
#elif RTOS_CFG_SMP
        else if(_runningMask & pT->bit)
        {
            uint8_t c;                  /* running on another core: that core re-picks */
            for(c = 0; c < RTOS_PORT_CORES; ++c)
                if(rtos_kernel_pCurrentOf[c] == pT)
                    rtos_port_ipi(c);
        }
#endif
    }
    rtos_port_exitCritical(cs);
}


void rtos_resume(uint8_t taskId)
{
    rtos_tcb_t *pT;
    const rtos_port_cs_t cs = rtos_port_enterCritical();

    RTOS_CHECK(taskId >= 1  &&  taskId < RTOS_NUM_TASKS, taskId, RTOS_NUM_TASKS);
    pT = &rtos_tcbAry[taskId];
    if(pT->flags & RTOS_TF_SUSPENDED)
    {
        pT->flags &= (uint8_t)~RTOS_TF_SUSPENDED;
        if(pT->flags & RTOS_TF_READY_PENDING)
        {
            pT->flags &= (uint8_t)~RTOS_TF_READY_PENDING;
            READY_ADD(pT);
            rtos_needSwitch = 1;
            rtos_kernel_schedule();
        }
    }
    rtos_port_exitCritical(cs);
}


void rtos_resumeFromIsr(uint8_t taskId)
{
    rtos_tcb_t * const pT = &rtos_tcbAry[taskId];

    RTOS_CHECK(taskId >= 1  &&  taskId < RTOS_NUM_TASKS, taskId, RTOS_NUM_TASKS);
    if((pT->flags & RTOS_TF_SUSPENDED) != 0)
    {
        pT->flags &= (uint8_t)~RTOS_TF_SUSPENDED;
        if(pT->flags & RTOS_TF_READY_PENDING)
        {
            pT->flags &= (uint8_t)~RTOS_TF_READY_PENDING;
            READY_ADD(pT);
            rtos_needSwitch = 1;        /* the ISR tail switches */
        }
    }
}
#endif


rtos_tick_t rtos_kernel_ticksToNextWake(void)
{
    rtos_tick_t next = RTOS_FOREVER;
    if(_pTimedHead != NULL)
    {
        const rtos_tickdiff_t d = (rtos_tickdiff_t)(_pTimedHead->wakeAt - rtos_tickCount);
        next = d <= 0 ? 0u : (rtos_tick_t)d;
    }
#if RTOS_CFG_SW_TIMERS
    {
        const rtos_tick_t t = rtos_kernel_timerTicksToNext();
        if(t < next)
            next = t;
    }
#endif
    return next;
}


bool rtos_getTaskInfo(uint8_t taskId, rtos_taskInfo_t *pInfo)
{
    const rtos_tcb_t *pT;
    rtos_port_cs_t cs;

    if(taskId >= RTOS_NUM_TASKS  ||  pInfo == NULL)
        return false;
    pT = &rtos_tcbAry[taskId];
    cs = rtos_port_enterCritical();
    if(taskId != RTOS_IDLE_TASK  &&  pT->taskFunc == NULL)
        pInfo->state = RTOS_TASK_NONE;
    else if(pT->waitKind == RTOS_WAIT_TERMINATED)
        pInfo->state = RTOS_TASK_TERMINATED;    /* before suspended: final either way */
    else if(pT->flags & RTOS_TF_SUSPENDED)
        pInfo->state = RTOS_TASK_SUSPENDED;
#if RTOS_CFG_SMP  &&  RTOS_CFG_RR_SLOTS
    else if(taskId == RTOS_IDLE_TASK ? pT == rtos_kernel_pCurrentOf[0] : smpCoreOf(pT) != RTOS_NO_CORE)
        pInfo->state = RTOS_TASK_RUNNING;   /* the slot's bit says a member runs; the cores say which */
#elif RTOS_CFG_SMP
    else if(taskId == RTOS_IDLE_TASK ? pT == rtos_kernel_pCurrentOf[0] : (_runningMask & pT->bit) != 0)
        pInfo->state = RTOS_TASK_RUNNING;
#else
    else if(pT == rtos_pCurrent)
        pInfo->state = RTOS_TASK_RUNNING;
#endif
    else if(RTOS_KERNEL_IS_READY(pT))
        pInfo->state = RTOS_TASK_READY;
    else
        pInfo->state = RTOS_TASK_BLOCKED;
    pInfo->prio = pT->prio;
    pInfo->effPrio = pT->effPrio;
    pInfo->waitKind = pInfo->state >= RTOS_TASK_BLOCKED ? pT->waitKind : RTOS_WAIT_NONE;
    pInfo->pWaitObj = pInfo->state >= RTOS_TASK_BLOCKED ? pT->pWaitObj : NULL;
    pInfo->hasTimeout = (pT->flags & RTOS_TF_IN_TIMED_LIST) != 0;
    pInfo->wakeAt = pT->wakeAt;
#if RTOS_CFG_STACK_CHECK
    pInfo->stackSize = pT->stackSize;
#else
    pInfo->stackSize = 0;
#endif
    pInfo->overruns = pT->cntOverrun;
#if RTOS_CFG_RUNTIME_STATS
    accountRunTimeAll();
    pInfo->runTime = pT->runTime;
#else
    pInfo->runTime = 0;
#endif
#if RTOS_CFG_SMP
    pInfo->core = smpCoreOf(pT);
#else
    pInfo->core = pInfo->state == RTOS_TASK_RUNNING ? 0u : RTOS_NO_CORE;
#endif
#if RTOS_CFG_RUNTIME_STATS >= 2
    pInfo->switches = pT->switches;
#else
    pInfo->switches = 0;
#endif
#if RTOS_KERNEL_MUTEX_HELD
    pInfo->mutexHeld = pT->mutexHeld;
#else
    pInfo->mutexHeld = 0;
#endif
    rtos_port_exitCritical(cs);
    pInfo->stackFree = rtos_getStackFree(taskId);
    return true;
}


rtos_runtime_t rtos_getTaskRunTime(uint8_t taskId)
{
#if RTOS_CFG_RUNTIME_STATS
    rtos_runtime_t t;
    const rtos_port_cs_t cs = rtos_port_enterCritical();

    RTOS_CHECK(taskId < RTOS_NUM_TASKS, taskId, RTOS_NUM_TASKS);
    accountRunTimeAll();
    t = rtos_tcbAry[taskId].runTime;
    rtos_port_exitCritical(cs);
    return t;
#else
    (void)taskId;
    return 0;
#endif
}


#if RTOS_CFG_SMP && RTOS_CFG_RUNTIME_STATS
/** The run time of every core's idle task added up: what the cores spent doing nothing. */
static rtos_runtime_t idleRunTimeSum(void)
{
    rtos_runtime_t sum = rtos_tcbAry[RTOS_IDLE_TASK].runTime;
    uint8_t c;
    for(c = 1; c < RTOS_PORT_CORES; ++c)
        sum += rtos_kernel_idleOf[c - 1u].runTime;
    return sum;
}

static rtos_runtime_t _coreLoadRefTime[RTOS_PORT_CORES], _coreLoadRefIdle[RTOS_PORT_CORES];

uint8_t rtos_getCoreLoad(uint8_t core)
{
    rtos_runtime_t total, idle, now, idleNow;
    rtos_port_cs_t cs;

    RTOS_CHECK(core < RTOS_PORT_CORES, core, RTOS_PORT_CORES);
    cs = rtos_port_enterCritical();
    accountRunTimeAll();
    now = _lastSwitchTimeOf[core];
    idleNow = idleOf(core)->runTime;
    total = now - _coreLoadRefTime[core];
    idle = idleNow - _coreLoadRefIdle[core];
    _coreLoadRefTime[core] = now;
    _coreLoadRefIdle[core] = idleNow;
    rtos_port_exitCritical(cs);
    return rtos_kernel_loadPercent(idle, total);
}
#endif

uint8_t rtos_getCpuLoad(void)
{
#if RTOS_CFG_RUNTIME_STATS
    rtos_runtime_t total, idle;
    const rtos_port_cs_t cs = rtos_port_enterCritical();

#if RTOS_CFG_SMP
    /* All cores: the idle time of every core against the interval times the core count,
       so that 100 % means every core busy throughout. accountRunTimeAll leaves every
       core's last switch time at now. */
    accountRunTimeAll();
    total = (_lastSwitchTimeOf[0] - _loadRefTime) * RTOS_PORT_CORES;
    idle = idleRunTimeSum() - _loadRefIdle;
    _loadRefTime = _lastSwitchTimeOf[0];
    _loadRefIdle = idleRunTimeSum();
#else
    accountRunTime();
    total = _lastSwitchTime - _loadRefTime;
    idle = rtos_tcbAry[RTOS_IDLE_TASK].runTime - _loadRefIdle;
    _loadRefTime = _lastSwitchTime;
    _loadRefIdle = rtos_tcbAry[RTOS_IDLE_TASK].runTime;
#endif
    rtos_port_exitCritical(cs);
    return rtos_kernel_loadPercent(idle, total);       /* outside the critical section */
#else
    return 0;
#endif
}


