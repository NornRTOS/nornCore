/**
 * @file test_rrsmp.c
 * Slots with several members on the SMP kernel (RTOS_CFG_RR_SLOTS with RTOS_CFG_SMP;
 * nornInternal/nornCore/nornCore-rr-slots.md, phases 3 and 6), built with 4 and 2 host
 * cores (test_rrsmp, test_rrsmp2). The model is dequeue on dispatch: a slot's ring holds
 * the members that are ready and not running, members of one slot run on several cores
 * at once, and the tick on core 0 counts every core's turn and sends an IPI when one ends
 * elsewhere. Like test_smp a hardware thread raises the tick for core 0 and the idle hook
 * on core 0 checks the invariants under the kernel lock, thousands of times:
 *
 *   - slot 1 has three members A, B, C with a slice of 2 that never block: they only get
 *     the CPU by rotation or by a free core, so all three running many times means the
 *     rotation works on SMP. The slot may run on every core but core 0, so every rotation
 *     goes by IPI, and core 0 (the driver and the idle hook) stays free to check. With
 *     four cores two members of slot 1 are seen running at the same time
 *   - a member is in exactly one place: in its slot's ring with no core, or on one core
 *     and out of the ring, or blocked; the ready mask says which rings are not empty
 *   - slot 2 (D and E, slice 1) is pinned to core 1 through E's id: both run on core 1
 *     only, rtos_getAffinity agrees for both ids, and the mutex they share (ceiling 2) is
 *     never found held: contended 0, one owner at a time, rtos_mutexCores one bit. They
 *     sleep between locks, so slot 1 gets core 1 too when there are only two cores
 *   - the rule that a ceiling mutex stays within one core is broken on purpose by the
 *     mutex T3 (pinned to core 0) shares with slot 1 (unpinned): rtos_mutexCores shows
 *     more than one bit, and the holder check still finds one owner at a time (the
 *     fallback waiters do their work)
 *   - no slot's head waits queued while a core it may run on runs a lower ranked task when
 *     no IPI is pending; rtos_getTaskInfo says RUNNING for the running members only
 *   - F, a fourth member of slot 1, is started at run time by D on core 1
 *     (rtos_startTaskInSlot), told to exit now and then, reaped and started again: a task
 *     started at run time must reach a free core like any wake-up (the kick in taskSetup),
 *     which the "waits" invariant checks while C sleeps now and then to leave a core free
 */

#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "rtos.h"
#include "rtos_kernel.h"

#define A   1u                          /* slot 1: A (primary), B, C: the rotating ones */
#define D   2u                          /* slot 2: D (primary), E: pinned to core 1 */
#define T3  3u                          /* slot 3: the driver, pinned to core 0 */
#define B   4u
#define C   5u
#define E   6u
#define F   7u                          /* slot 1's member started at run time */
#define ROUNDS 300u

static uint8_t _stackA[16], _stackB[16], _stackC[16], _stackD[16], _stackE[16], _stack3[16], _stackF[16];
static volatile bool _exitF;
static volatile uint32_t _startsF, _reapsF;
static rtos_mutex_t _m2  = RTOS_MUTEX_INIT(2);          /* slot 2's: within core 1 */
static rtos_mutex_t _m13 = RTOS_MUTEX_INIT(3);          /* T3's and slot 1's: across cores */
static unsigned _checks, _fails;
static unsigned long _idleLoops, _invariantChecks;
static volatile bool _done, _stop, _finished;

static volatile uint32_t _coreMask[RTOS_NUM_TASKS];     /* cores each task has run on */
static volatile uint32_t _runs[RTOS_NUM_TASKS];         /* work loops per task */
static volatile uint32_t _violations, _violationKind[9], _rounds, _parallelSeen;
static volatile uint32_t _holderErrors;
static volatile uint8_t _holder2 = RTOS_NO_TASK, _holder13 = RTOS_NO_TASK;
static char _first[800];

#define CHECK(cond)  check((cond), #cond, __LINE__)
static void check(bool ok, const char *what, int line)
{
    ++ _checks;
    if(!ok)
    {
        ++ _fails;
        printf("CHECK FAILED line %d: %s\n", line, what);
    }
}

static void atomicOr(volatile uint32_t *p, uint32_t v) { (void)__atomic_fetch_or(p, v, __ATOMIC_RELAXED); }
static void atomicInc(volatile uint32_t *p) { (void)__atomic_fetch_add(p, 1u, __ATOMIC_RELAXED); }

static void spin(unsigned n)
{
    volatile unsigned k = n;
    while(k-- > 0)
        ;
}

/** Hold \a pM for a moment and check that nobody else holds it meanwhile. */
static void hold(rtos_mutex_t *pM, volatile uint8_t *pHolder, uint8_t me, unsigned n)
{
    rtos_mutexLock(pM);
    if(*pHolder != RTOS_NO_TASK)
        atomicInc(&_holderErrors);
    *pHolder = me;
    spin(n);
    if(*pHolder != me)
        atomicInc(&_holderErrors);
    *pHolder = RTOS_NO_TASK;
    rtos_mutexUnlock(pM);
}

static void park(void)
{
    if(_stop)
        rtos_delay(RTOS_FOREVER);
}

/** Slot 1: never blocks (C sleeps now and then, to leave a core free for a member started
    at run time); the turn ends by the tick only. Shares _m13 with T3. F exits when told. */
static void rotating(void *arg)
{
    const uint8_t me = (uint8_t)(uintptr_t)arg;
    for(;;)
    {
        park();
        if(me == F  &&  _exitF)
            rtos_exit();
        atomicOr(&_coreMask[me], 1ul << rtos_port_coreId());
        atomicInc(&_runs[me]);
        spin(5000);
        hold(&_m13, &_holder13, me, 500);
        spin(5000);
        if(me == C  &&  (_runs[me] % 8u) == 0u  &&  !_stop)
            rtos_delay(3);
    }
}

static void manageF(void);

/** Slot 2: pinned to core 1; D and E share _m2 and sleep between the locks. D runs F's life
    cycle (manageF). */
static void pinned(void *arg)
{
    const uint8_t me = (uint8_t)(uintptr_t)arg;
    for(;;)
    {
        park();
        atomicOr(&_coreMask[me], 1ul << rtos_port_coreId());
        atomicInc(&_runs[me]);
        hold(&_m2, &_holder2, me, 2000);
        if(me == D  &&  !_stop)
            manageF();
        spin(3000);
        rtos_delay(2);
    }
}

/** The driver on core 0: woken by every tick, locks _m13 across the cores. */
static void driver(void *arg)
{
    (void)arg;
    for(;;)
    {
        rtos_delay(1);
        park();
        atomicOr(&_coreMask[T3], 1ul << rtos_port_coreId());
        atomicInc(&_runs[T3]);
        hold(&_m13, &_holder13, T3, 1000);
        if(__atomic_add_fetch(&_rounds, 1u, __ATOMIC_RELAXED) >= ROUNDS)
            _done = true;
    }
}

/** F's life cycle, run by D on core 1 (above slot 1, so core 1's own pick never takes F,
    and D spins on before it blocks: a task started at run time must reach a free core by
    the kick in taskSetup, not by the starter's next switch). Started, told to exit every
    40 rounds until near the end, reaped once terminated, started again (so it runs and
    parks at the stop). */
static void manageF(void)
{
    const uint32_t r = _rounds;
    rtos_taskInfo_t info;
    if(!rtos_getTaskInfo(F, &info)  ||  info.state == RTOS_TASK_NONE)
    {
        if(rtos_startTaskInSlot(F, A, 2, rotating, (void *)(uintptr_t)F, _stackF, sizeof _stackF) == RTOS_OK)
            atomicInc(&_startsF);
    }
    else if(info.state == RTOS_TASK_TERMINATED)
    {
        _exitF = false;
        if(rtos_reapTask(F) == RTOS_OK)
            atomicInc(&_reapsF);
    }
    else if(r % 40u == 0u  &&  r + 40u < ROUNDS)
        _exitF = true;
}

/** The hardware: a tick every 200 us for core 0 until the test is done. */
static void hardware(void)
{
    while(!_finished)
    {
        struct timespec ts = { 0, 200000L };
        (void)nanosleep(&ts, NULL);
        rtos_host_tick();
    }
}

/* ---- the invariants, checked from the idle hook under the kernel lock ------------------ */

static bool ranksAbove(const rtos_tcb_t *pA, const rtos_tcb_t *pB)
{
    if(pA->effPrio != pB->effPrio)
        return pA->effPrio > pB->effPrio;
    if((pA->effPrio != pA->prio) != (pB->effPrio != pB->prio))
        return pA->effPrio != pA->prio;
    return pA->prio > pB->prio;
}

static rtos_taskmask_t s_bit(uint8_t s) { return (rtos_taskmask_t)((rtos_taskmask_t)1u << s); }

static void violation(unsigned kind, const char *what, uint8_t c)
{
    atomicInc(&_violations);
    atomicInc(&_violationKind[kind]);
    if(_first[0] == 0)
    {

        const rtos_taskmask_t rdy = rtos_kernel_getReadyMask();
        int n = snprintf(_first, sizeof _first, "%s (core %u, ready %x running %x, heads %u %u %u, cores:", what, c,
                         (unsigned)rdy, (unsigned)rtos_kernel_getRunningMask(),
                         (rdy & 2u) ? rtos_kernel_slotHead[1]->id : 0u, (rdy & 4u) ? rtos_kernel_slotHead[2]->id : 0u,
                         (rdy & 8u) ? rtos_kernel_slotHead[3]->id : 0u);
        for(c = 0; c < RTOS_PORT_CORES  &&  n > 0  &&  (size_t)n < sizeof _first; ++c)
            n += snprintf(_first + n, sizeof _first - (size_t)n, " [%u ns%u ipi%d]", rtos_kernel_pCurrentOf[c]->id,
                          rtos_kernel_needSwitchOf[c], rtos_host_ipiPending(c));
        {
            uint8_t t;
            for(t = 1; t < RTOS_NUM_TASKS  &&  n > 0  &&  (size_t)n < sizeof _first; ++t)
            {
                const rtos_tcb_t * const pT = &rtos_tcbAry[t];
                n += snprintf(_first + n, sizeof _first - (size_t)n, " {%u wk%u eff%u mh%u f2%x rq%d rc%u w%s}", t, pT->waitKind, pT->effPrio,
                              pT->mutexHeld, pT->flags2, pT->pRqNext != NULL, pT->runningCore,
                              pT->pWaiters == &_m13.waiters ? "m13" : pT->pWaiters == &_m2.waiters ? "m2" : pT->pWaiters ? "?" : "-");
            }
            if(n > 0  &&  (size_t)n < sizeof _first)
                snprintf(_first + n, sizeof _first - (size_t)n, " m13 own%u w%x m2 own%u w%x boosted %x",
                         _m13.owner, (unsigned)_m13.waiters, _m2.owner, (unsigned)_m2.waiters, (unsigned)rtos_kernel_boostedMask);
        }
    }
}

/** True if \a pT is linked in slot \a s's ring (walked from the head; the ring is not empty). */
static bool inRing(uint8_t s, const rtos_tcb_t *pT)
{
    const rtos_tcb_t * const pHead = rtos_kernel_slotHead[s];
    const rtos_tcb_t *p = pHead;
    do
    {
        if(p == pT)
            return true;
        p = p->pRqNext;
    }
    while(p != pHead);
    return false;
}

static void checkInvariant(void)
{
    const rtos_cs_t cs = rtos_enterCritical();
    const rtos_taskmask_t ready = rtos_kernel_getReadyMask();
    const rtos_taskmask_t running = rtos_kernel_getRunningMask();
    uint8_t c, s, t;
    bool pending = false;
    unsigned slot1Running = 0;

    for(c = 0; c < RTOS_PORT_CORES; ++c)
        if(rtos_host_ipiPending(c)  ||  rtos_kernel_needSwitchOf[c])
            pending = true;
    if((running & 1u) != 0)
        violation(0, "an idle bit as running", 0);
    for(c = 0; c < RTOS_PORT_CORES; ++c)
    {
        const rtos_tcb_t * const pCur = rtos_kernel_pCurrentOf[c];
        uint8_t d;
        if(pCur->prio == RTOS_IDLE_TASK)
            continue;
        if(pCur->runningCore != c  ||  pCur->pRqNext != pCur  ||  pCur->pRqPrev != pCur)
            violation(1, "running but not marked so (runningCore, own ring of one)", c);
        if((ready & pCur->bit) != 0  &&  inRing(pCur->prio, pCur))
            violation(2, "running and in its slot's ring", c);
        if(pCur->prio == D  &&  c != 1)
            violation(3, "slot 2 off core 1", c);
        if(pCur->prio == A)
            ++ slot1Running;
        {
            rtos_taskInfo_t info;
            if(!rtos_getTaskInfo(pCur->id, &info)  ||  info.state != RTOS_TASK_RUNNING  ||  info.core != c)
                violation(4, "getTaskInfo of the running member", c);
        }
        for(d = (uint8_t)(c + 1u); d < RTOS_PORT_CORES; ++d)
            if(rtos_kernel_pCurrentOf[d] == pCur)
                violation(5, "one task on two cores", c);
    }
    if(slot1Running > 1)
        atomicInc(&_parallelSeen);
    /* Queued members: no core, in the ring of a slot whose bit is set, and READY. */
    for(t = 1; t < RTOS_NUM_TASKS; ++t)
    {
        const rtos_tcb_t * const pT = &rtos_tcbAry[t];
        rtos_taskInfo_t info;
        if(pT->pRqNext == NULL  ||  pT->runningCore != RTOS_NO_CORE)
            continue;
        if((ready & pT->bit) == 0  ||  !inRing(pT->prio, pT))
            violation(6, "a queued member outside its slot's ring", 0);
        if(rtos_getTaskInfo(t, &info)  &&  info.state == RTOS_TASK_RUNNING)
            violation(4, "getTaskInfo RUNNING for a queued member", 0);
    }
    for(s = 1; s < RTOS_KERNEL_SLOTS_END; ++s)
    {
        const rtos_tcb_t *pHead, *p;
        if((ready & s_bit(s)) == 0)
            continue;
        pHead = rtos_kernel_slotHead[s];
        /* The ring is ordered by rank from the head (phase 5): no member ranks above the
           one before it; nobody in it runs. */
        for(p = pHead->pRqNext; p != pHead; p = p->pRqNext)
            if(ranksAbove(p, p->pRqPrev))
                violation(8, "a ring out of rank order", s);
        if(pHead->runningCore != RTOS_NO_CORE)
            violation(2, "a ring's head runs", s);
        /* No slot's head waits queued while a worse task runs where the slot may run. */
        if(!pending)
            for(c = 0; c < RTOS_PORT_CORES; ++c)
                if((rtos_getAffinity(s) & (1u << c)) != 0  &&  ranksAbove(pHead, rtos_kernel_pCurrentOf[c]))
                    violation(7, "a slot waits while a worse task runs", c);
    }
    if(!pending)
        ++ _invariantChecks;
    rtos_exitCritical(cs);
}

static bool allParked(void)
{
    const rtos_cs_t cs = rtos_enterCritical();
    bool parked = rtos_kernel_getRunningMask() == 0;
    uint8_t t;
    for(t = 1; t < RTOS_NUM_TASKS; ++t)
    {
        rtos_taskInfo_t info;
        if(!rtos_getTaskInfo(t, &info)  ||  info.state != RTOS_TASK_BLOCKED  ||  info.hasTimeout)
            parked = false;
    }
    rtos_exitCritical(cs);
    return parked;
}

void test_idleHook(void)
{
    if(_done)
    {
        uint32_t slot1 = _coreMask[A] | _coreMask[B] | _coreMask[C];
        _stop = true;
        if(!allParked())
        {
            if(++_idleLoops > 20000000ul)
            {
                printf("FAIL: the tasks did not park (%lu rounds)\n", (unsigned long)_rounds);
                exit(1);
            }
            return;
        }
        _finished = true;
        CHECK(rtos_kernel_coresUp == RTOS_PORT_CORES);
        CHECK(_violations == 0);
        if(_violations != 0)
            printf("   violations by kind: idle %lu marks %lu ring %lu pin %lu info %lu two-cores %lu queued %lu waits %lu order %lu; first: %s\n",
                   (unsigned long)_violationKind[0], (unsigned long)_violationKind[1], (unsigned long)_violationKind[2],
                   (unsigned long)_violationKind[3], (unsigned long)_violationKind[4], (unsigned long)_violationKind[5],
                   (unsigned long)_violationKind[6], (unsigned long)_violationKind[7], (unsigned long)_violationKind[8], _first);
        CHECK(_invariantChecks > 100u);
        CHECK(_holderErrors == 0);
        /* rotation: every member of slot 1 ran many times although none ever blocks */
        CHECK(_runs[A] > 10u  &&  _runs[B] > 10u  &&  _runs[C] > 10u);
        CHECK(_runs[D] > 10u  &&  _runs[E] > 10u);
        /* the member started at run time: several lives, on the slot's cores, never core 0 */
        CHECK(_startsF >= 3u  &&  _reapsF >= 2u  &&  _runs[F] > 10u);
        CHECK((_coreMask[F] & 1ul) == 0  &&  _coreMask[F] != 0);
        CHECK(_runs[T3] >= ROUNDS);
        /* affinity per slot */
        CHECK(_coreMask[D] == (1ul << 1)  &&  _coreMask[E] == (1ul << 1));
        CHECK(rtos_getAffinity(D) == (1u << 1)  &&  rtos_getAffinity(E) == (1u << 1));
        CHECK(_coreMask[T3] == 1ul);
        CHECK((slot1 & 1ul) == 0  &&  slot1 != 0);                          /* never on core 0 */
        CHECK(RTOS_PORT_CORES == 2  ||  (slot1 & ~3ul) != 0);              /* 4 cores: on core 2 or 3 */
        CHECK(RTOS_PORT_CORES == 2  ||  _parallelSeen > 0);                 /* 4 cores: two members at once */
        CHECK(rtos_getAffinity(B) == ((1u << RTOS_PORT_CORES) - 1u) - 1u);
        /* the mutex within core 1: never contended, one core */
        CHECK(rtos_mutexContended(&_m2) == 0);
        CHECK(rtos_mutexCores(&_m2) == (1u << 1));
        /* the mutex across cores: the rule is broken, and rtos_mutexCores shows it */
        CHECK((rtos_mutexCores(&_m13) & (rtos_mutexCores(&_m13) - 1u)) != 0);
        printf("   cores %u: coreMask A %lx B %lx C %lx D %lx E %lx T3 %lx F %lx, runs %lu %lu %lu / %lu %lu / %lu / F %lu (%lu starts, %lu reaps), m13 contended %u cores %x, invariant checks %lu, slot 1 parallel %lu\n",
               RTOS_PORT_CORES, (unsigned long)_coreMask[A], (unsigned long)_coreMask[B], (unsigned long)_coreMask[C],
               (unsigned long)_coreMask[D], (unsigned long)_coreMask[E], (unsigned long)_coreMask[T3], (unsigned long)_coreMask[F],
               (unsigned long)_runs[A], (unsigned long)_runs[B], (unsigned long)_runs[C], (unsigned long)_runs[D],
               (unsigned long)_runs[E], (unsigned long)_runs[T3], (unsigned long)_runs[F], (unsigned long)_startsF, (unsigned long)_reapsF,
               rtos_mutexContended(&_m13), rtos_mutexCores(&_m13), _invariantChecks, (unsigned long)_parallelSeen);
        printf("%s: test_rrsmp (%u checks, %u failures, %lu idle loops, %lu rounds)\n",
               _fails == 0 ? "PASS" : "FAIL", _checks, _fails, _idleLoops, (unsigned long)_rounds);
        rtos_host_joinHardware();
        exit(_fails == 0 ? 0 : 1);
    }
    if(++_idleLoops > 20000000ul)
    {
        printf("FAIL: runaway (%u checks, %u failures, %lu rounds)\n", _checks, _fails, (unsigned long)_rounds);
        exit(1);
    }
    if(rtos_kernel_coresUp != RTOS_PORT_CORES)
        return;                         /* a core not up yet looks idle while slots it alone may run wait */
    if(_idleLoops % 2000000ul == 0ul)
        printf("   ... %lu idle loops, %lu rounds, runs %lu %lu %lu / %lu %lu / %lu\n", _idleLoops, (unsigned long)_rounds,
               (unsigned long)_runs[A], (unsigned long)_runs[B], (unsigned long)_runs[C], (unsigned long)_runs[D],
               (unsigned long)_runs[E], (unsigned long)_runs[T3]);
    checkInvariant();
}

int main(void)
{
    rtos_init();
    CHECK(RTOS_CFG_SMP == 1  &&  RTOS_PORT_CORES >= 2);
    rtos_createTask(A, rotating, (void *)(uintptr_t)A, _stackA, sizeof _stackA);
    rtos_setTimeSlice(A, 2);
    rtos_createTaskInSlot(B, 1, 2, rotating, (void *)(uintptr_t)B, _stackB, sizeof _stackB);
    rtos_createTaskInSlot(C, 1, 2, rotating, (void *)(uintptr_t)C, _stackC, sizeof _stackC);
    rtos_createTask(D, pinned, (void *)(uintptr_t)D, _stackD, sizeof _stackD);
    rtos_setTimeSlice(D, 1);
    rtos_createTaskInSlot(E, 2, 1, pinned, (void *)(uintptr_t)E, _stackE, sizeof _stackE);
    rtos_createTask(T3, driver, NULL, _stack3, sizeof _stack3);
    rtos_setAffinity(E, 1u << 1);               /* through the extra member's id: the slot's */
    CHECK(rtos_getAffinity(D) == (1u << 1));
    rtos_setAffinity(C, (uint8_t)(((1u << RTOS_PORT_CORES) - 1u) - 1u));   /* slot 1: every core but 0 */
    rtos_setAffinity(T3, 1u);
    rtos_host_startHardware(hardware);
    rtos_start();
    return 0;
}
