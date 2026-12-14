/**
 * @file test_rr.c
 * Slots with several members (RTOS_CFG_RR_SLOTS; nornInternal/nornCore/nornCore-rr-slots.md,
 * phase 2), trace based like test_prio. Slot 1 has three members, A (id 1, the primary),
 * B (id 5) and C (id 6), with a slice of two ticks; S (id 4, slot 4) is the script that
 * drives the scenarios and checks the kernel's state through rtos_kernel.h. Every tick is
 * a call of rtos_host_tick() from a member, so the whole run is deterministic and the
 * expected trace is worked out by hand:
 *
 *   1. Rotation: A, B, C get two ticks each in turn. S wakes on a tick in the middle of
 *      A's second turn: A is still the head with one tick left, and resumes when S blocks.
 *      S wakes again in the middle of C's turn: C is the head with one tick left, and B's
 *      slice was refilled when B's turn ended.
 *   2. Waiting on one semaphore: C, A, B block on it in that order (C is the head). The
 *      slot's bit stays in the waiter mask until the last of them is woken; the wake-ups
 *      are FIFO (C, A, B) and the woken members run in that order.
 *   3. Timeout while a sibling waits: A waits with a timeout, B for ever. A's timeout must
 *      leave the bit for B, and the give that follows goes to B, not to A.
 *   4. A held mutex freezes the turn: A holds M (ceiling 1) for five ticks with B and C
 *      ready; no rotation until the unlock, which rotates at once (so the unlocking member
 *      is preempted and parks when its turn comes back). B and C lock M in turn the same
 *      way: nobody ever finds it held (contended 0).
 *   5. rtos_yield rotates without a tick; a yield with no sibling ready does nothing.
 *   6. Suspend of a ready member takes it out of the ring but leaves the slot ready; resume
 *      puts it last.
 *
 * rtos_delay(n) wakes on the (n + 1)th tick (see the comment in rtos_delay), so a delay
 * started on tick t by S, which runs first on every tick it wakes on, ends on tick t + n + 1.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rtos.h"
#include "rtos_kernel.h"

#define A   1u
#define S   4u
#define B   5u
#define C   6u

static uint8_t _stackA[1], _stackB[1], _stackC[1], _stackS[1];
static rtos_sem_t _sem = RTOS_SEM_INIT_BINARY(0);
static rtos_mutex_t _m = RTOS_MUTEX_INIT(1);
static uint32_t _idleLoops;
static volatile uint8_t _mode;      /* what the members do in their loop */
static volatile bool _done;
enum { M_TICK = 0, M_SEM, M_SEMTO, M_MUTEX, M_YIELD, M_PARK, M_SPIN };

typedef struct entry { uint8_t task; const char *tag; long value; } entry_t;
static entry_t _trace[160];
static unsigned _n;

static void trace(uint8_t task, const char *tag, long value)
{
    if(_n < 160  &&  !_done)
    {
        _trace[_n].task = task; _trace[_n].tag = tag; _trace[_n].value = value;
        ++ _n;
    }
}

static const entry_t _expected[] =
{
    /* 1: rotation, two ticks each; S wakes at tick 7 (A's turn, one left) and at 11 */
    { A, "t", 0 }, { A, "t", 1 },
    { B, "t", 2 }, { B, "t", 3 },
    { C, "t", 4 }, { C, "t", 5 },
    { A, "t", 6 },
    { S, "wake", 7 }, { S, "head", A }, { S, "left", 1 },
    { A, "t", 7 },
    { B, "t", 8 }, { B, "t", 9 },
    { C, "t", 10 },
    { S, "wake", 11 }, { S, "head", C }, { S, "left", 1 }, { S, "leftB", 2 },  /* B refilled at 10 */
    /* 2: three members on one semaphore; S wakes at 18 */
    { C, "waitSem", 0 }, { A, "waitSem", 0 }, { B, "waitSem", 0 },
    { S, "slotReady", 0 }, { S, "semBit", 1 },
    { S, "give", 1 }, { S, "semBit", 1 },
    { S, "give", 2 }, { S, "semBit", 1 },
    { S, "give", 3 }, { S, "semBit", 0 },
    { C, "gotSem", 0 }, { C, "parked", 0 }, { A, "gotSem", 0 }, { A, "parked", 0 },
    { B, "gotSem", 0 }, { B, "parked", 0 },
    /* 3: A times out while B waits (C stays parked); S wakes at 21, 27, 30 */
    { A, "waitSemTo", 0 }, { B, "waitSem", 0 },
    { A, "timedOut", 1 }, { A, "parked", 0 },
    { S, "semBit", 1 }, { S, "give", 1 },
    { B, "gotSem", 0 }, { B, "parked", 0 },
    /* 4: the mutex freezes the turn (five ticks each, no rotation), the unlock rotates */
    { S, "tick", 30 },
    { A, "lockM", 0 },
    { A, "t", 30 }, { A, "t", 31 }, { A, "t", 32 }, { A, "t", 33 }, { A, "t", 34 },
    { A, "leftHeld", 0 }, { A, "unlockM", 0 },
    { B, "lockM", 0 },
    { B, "t", 35 }, { B, "t", 36 }, { B, "t", 37 }, { B, "t", 38 }, { B, "t", 39 },
    { B, "leftHeld", 0 }, { B, "unlockM", 0 },
    { C, "lockM", 0 },
    { C, "t", 40 }, { C, "t", 41 }, { C, "t", 42 }, { C, "t", 43 }, { C, "t", 44 },
    { C, "leftHeld", 0 }, { C, "unlockM", 0 },
    { A, "parked", 0 }, { B, "parked", 0 }, { C, "parked", 0 },
    { S, "contended", 0 },                                   /* S wakes at 51 */
    /* 5: yield rotates without a tick: A, B, C, A, B, C, then C alone */
    { A, "yield", 0 }, { B, "yield", 0 }, { C, "yield", 0 },
    { A, "yield", 1 }, { B, "yield", 1 }, { C, "yield", 1 },
    { A, "parked", 0 }, { B, "parked", 0 },
    { C, "yieldAlone", 0 }, { C, "parked", 0 },
    /* 6: suspend and resume of a ready member; S wakes at 55 and 61 */
    { S, "tick", 55 },
    { S, "suspendB", RTOS_TASK_SUSPENDED }, { S, "slotReady", 1 }, { S, "members", 2 },
    { S, "resumeB", RTOS_TASK_READY }, { S, "members", 3 },
    { A, "t", 55 }, { A, "t", 56 }, { C, "t", 57 }, { C, "t", 58 }, { B, "t", 59 }, { B, "t", 60 },
    { S, "end", 0 },
};

static void verify(void)
{
    unsigned i, failures = 0;
    const unsigned expected = (unsigned)(sizeof(_expected) / sizeof(_expected[0]));
    for(i=0; i<_n || i<expected; ++i)
    {
        const bool ok = i < _n  &&  i < expected
                        &&  _trace[i].task == _expected[i].task
                        &&  strcmp(_trace[i].tag, _expected[i].tag) == 0
                        &&  _trace[i].value == _expected[i].value;
        if(!ok)
        {
            ++ failures;
            printf("  %3u: got %s (task %u, %ld), expected %s (task %u, %ld)\n", i,
                   i < _n ? _trace[i].tag : "(nothing)", i < _n ? _trace[i].task : 0u, i < _n ? _trace[i].value : 0L,
                   i < expected ? _expected[i].tag : "(nothing)", i < expected ? _expected[i].task : 0u,
                   i < expected ? _expected[i].value : 0L);
        }
    }
    printf("%s: test_rr (%u entries, %u failures, %lu idle loops)\n", failures == 0 ? "PASS" : "FAIL",
           _n, failures, (unsigned long)_idleLoops);
    exit(failures == 0 ? 0 : 1);
}

void test_idleHook(void)
{
    if(_done) verify();
    if(++_idleLoops > 100000ul) { printf("FAIL: runaway\n"); verify(); }
    rtos_host_tick();
}

static uint8_t stateOf(uint8_t task)
{
    rtos_taskInfo_t info;
    rtos_getTaskInfo(task, &info);
    return info.state;
}

static int readyMembers(uint8_t slot)
{
    int n = 1;
    const rtos_tcb_t *p;
    for(p = rtos_kernel_slotHead[slot]->pRqNext; p != rtos_kernel_slotHead[slot]; p = p->pRqNext)
        ++ n;
    return n;
}

/* ---- the members ------------------------------------------------------------------- */

/* Park: block for good (the script resumes a member by notification for the next phase). */
static void park(uint8_t me)
{
    uint16_t v;
    trace(me, "parked", 0);
    (void)rtos_notifyWait(&v, RTOS_FOREVER);
}

static void member(void *arg)
{
    const uint8_t me = (uint8_t)(uintptr_t)arg;
    int yields = 0;

    for(;;)
    {
        switch(_mode)
        {
        case M_TICK:
            trace(me, "t", (long)rtos_tickCount);
            rtos_host_tick();
            break;
        case M_SEM:
            trace(me, "waitSem", 0);
            (void)rtos_semTake(&_sem, RTOS_FOREVER);
            trace(me, "gotSem", 0);
            park(me);
            break;
        case M_SEMTO:
            if(me == A)
            {
                trace(me, "waitSemTo", 0);
                trace(me, "timedOut", !rtos_semTake(&_sem, 2));
                park(me);
            }
            else if(me == B)
            {
                trace(me, "waitSem", 0);
                (void)rtos_semTake(&_sem, RTOS_FOREVER);
                trace(me, "gotSem", 0);
                park(me);
            }
            else
                park(me);               /* not reached: C is not woken for this phase */
            break;
        case M_MUTEX:
            {
                int t;
                rtos_mutexLock(&_m);
                trace(me, "lockM", 0);
                for(t = 0; t < 5; ++t)
                {
                    trace(me, "t", (long)rtos_tickCount);
                    rtos_host_tick();
                }
                trace(me, "leftHeld", rtos_tcbAry[me].rrLeft);   /* the turn ended at the second tick: 0, and it stays 0 */
                trace(me, "unlockM", 0);
                rtos_mutexUnlock(&_m);  /* the pending rotation happens here: a sibling runs */
                park(me);
            }
            break;
        case M_YIELD:
            trace(me, "yield", yields);
            ++ yields;
            rtos_yield();
            if(yields == 2)
            {
                if(me == C)
                {
                    rtos_yield();       /* A and B have parked: must come straight back */
                    trace(me, "yieldAlone", 0);
                }
                park(me);
            }
            break;
        case M_PARK:
            park(me);
            break;
        default:                        /* M_SPIN: hand the CPU around on ticks, no trace */
            rtos_host_tick();
            break;
        }
    }
}

/* ---- the script ---------------------------------------------------------------------- */

static void script(void *arg)
{
    (void)arg;

    /* 1 */
    rtos_delay(6);
    trace(S, "wake", (long)rtos_tickCount);
    trace(S, "head", rtos_kernel_slotHead[1]->id);
    trace(S, "left", rtos_kernel_slotHead[1]->rrLeft);
    rtos_delay(3);
    trace(S, "wake", (long)rtos_tickCount);
    trace(S, "head", rtos_kernel_slotHead[1]->id);
    trace(S, "left", rtos_kernel_slotHead[1]->rrLeft);
    trace(S, "leftB", rtos_tcbAry[B].rrLeft);

    /* 2 */
    _mode = M_SEM;
    rtos_delay(6);                      /* C, A, B block; idle ticks us awake */
    trace(S, "slotReady", (rtos_kernel_getReadyMask() >> 1) & 1u);
    trace(S, "semBit", (_sem.waiters >> 1) & 1u);
    rtos_semGive(&_sem); trace(S, "give", 1); trace(S, "semBit", (_sem.waiters >> 1) & 1u);
    rtos_semGive(&_sem); trace(S, "give", 2); trace(S, "semBit", (_sem.waiters >> 1) & 1u);
    rtos_semGive(&_sem); trace(S, "give", 3); trace(S, "semBit", (_sem.waiters >> 1) & 1u);

    rtos_delay(2);                      /* the members run C, A, B and park */

    /* 3: A waits with a timeout of 2, B for ever; idle ticks; A times out and parks */
    _mode = M_SEMTO;
    rtos_notify(A, 1, RTOS_NOTIFY_SET);
    rtos_notify(B, 1, RTOS_NOTIFY_SET);
    rtos_delay(5);
    trace(S, "semBit", (_sem.waiters >> 1) & 1u);
    rtos_semGive(&_sem); trace(S, "give", 1);
    rtos_delay(2);                      /* B gets it and parks */

    /* 4: wake the three into the mutex phase; A is first in the ring (woken first) */
    _mode = M_MUTEX;
    trace(S, "tick", (long)rtos_tickCount);         /* the members' ticks below count from here */
    rtos_notify(A, 1, RTOS_NOTIFY_SET);
    rtos_notify(B, 1, RTOS_NOTIFY_SET);
    rtos_notify(C, 1, RTOS_NOTIFY_SET);
    rtos_delay(20);                     /* 15 ticks of mutex holding, then idle ticks: all parked */
    trace(S, "contended", rtos_mutexContended(&_m));

    /* 5 */
    _mode = M_YIELD;
    rtos_notify(A, 1, RTOS_NOTIFY_SET);
    rtos_notify(B, 1, RTOS_NOTIFY_SET);
    rtos_notify(C, 1, RTOS_NOTIFY_SET);
    rtos_delay(3);                      /* no ticks from the members: idle ticks once they park */

    /* 6: wake them into the tick loop with B suspended first */
    _mode = M_TICK;
    trace(S, "tick", (long)rtos_tickCount);
    rtos_notify(A, 1, RTOS_NOTIFY_SET);
    rtos_notify(B, 1, RTOS_NOTIFY_SET);
    rtos_notify(C, 1, RTOS_NOTIFY_SET);
    rtos_suspend(B);
    trace(S, "suspendB", stateOf(B));
    trace(S, "slotReady", (rtos_kernel_getReadyMask() >> 1) & 1u);
    trace(S, "members", readyMembers(1));
    rtos_resume(B);
    trace(S, "resumeB", stateOf(B));
    trace(S, "members", readyMembers(1));
    rtos_delay(5);                      /* A 2, C 2, B 2: B went in last */
    trace(S, "end", 0);
    _done = true;                       /* no more trace; the members park, idle verifies */
    _mode = M_PARK;
    for(;;)
        rtos_delay(100);
}

int main(void)
{
    rtos_init();
    rtos_createTask(A, member, (void *)(uintptr_t)A, _stackA, sizeof(_stackA));
    rtos_setTimeSlice(A, 2);
    rtos_createTaskInSlot(B, 1, 2, member, (void *)(uintptr_t)B, _stackB, sizeof(_stackB));
    rtos_createTaskInSlot(C, 1, 2, member, (void *)(uintptr_t)C, _stackC, sizeof(_stackC));
    rtos_createTask(S, script, NULL, _stackS, sizeof(_stackS));
    rtos_start();
    return 0;
}
