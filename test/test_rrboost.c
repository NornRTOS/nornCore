/**
 * @file test_rrboost.c
 * A member boosted by a mutex ceiling in a ring with unboosted siblings (RTOS_CFG_RR_SLOTS;
 * nornInternal/nornCore/nornCore-rr-slots.md, phase 5). The ring of a slot is ordered by
 * rank: a boosted member goes ahead of the members it ranks above (readyAdd), and a member
 * whose effective priority changes while queued is put back at its place
 * (rtos_kernel_rrRerank), so that the head is always the member to run and the pick never
 * has to look behind it. Both cases need a holder that blocks while holding, which the
 * ceiling protocol forbids but the fallback waiters handle, so this is the fallback's
 * quality: without the ordering an owner at the ceiling would wait behind siblings at the
 * base priority, a priority inversion for everything between.
 *
 * Slot 1 has three members, A (id 1, the primary), B (id 5) and C (id 6), no slice; S (id
 * 4) is the script. Trace based like test_rr: every tick is a call of rtos_host_tick() from
 * a member or the idle hook, so the run is deterministic and the expected trace is worked
 * out by hand. rtos_delay(n) started on tick t ends on tick t + n + 1.
 *
 *   1. Hand-over to a sibling behind the head. A locks M1 (ceiling 3) and blocks while
 *      holding; B tries M1 and waits (contended 1); C spins on ticks. A wakes boosted: it
 *      goes in ahead of C and runs at once. A's unlock hands M1 to B, which is made ready
 *      last and then raised to the ceiling: it moves to the head and runs at once, before
 *      A continues and before C.
 *   2. The head lowered below a boosted sibling. A locks M1 (ceiling 3) and blocks while
 *      holding; B locks M2 (ceiling 2) and spins. A wakes ahead of B (3 ranks above 2) and
 *      runs; its unlock lowers it below B: A goes behind B and C, and B runs at the
 *      ceiling before A continues.
 *   3. Two members boosted at once, one of them queued, against another slot. A locks M1
 *      (ceiling 3) and blocks while holding; B locks M3 (ceiling 3 too) and spins; A wakes
 *      boosted behind B (equal rank, FIFO); X, in slot 2, wakes a tick later and must wait:
 *      B runs at 3. B's unlock lowers B: A, still at 3 and now the head, must run before X
 *      at 2. The slot's one bit in the boosted mask must say so although B just lost its
 *      boost.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rtos.h"
#include "rtos_kernel.h"

#define A   1u
#define X   2u                      /* slot 2: between the slot and the ceilings */
#define S   4u
#define B   5u
#define C   6u

static uint8_t _stackA[1], _stackB[1], _stackC[1], _stackS[1], _stackX[1];
static rtos_mutex_t _m1 = RTOS_MUTEX_INIT(3);
static rtos_mutex_t _m2 = RTOS_MUTEX_INIT(2);
static rtos_mutex_t _m3 = RTOS_MUTEX_INIT(3);
static uint32_t _idleLoops;
static volatile uint8_t _phase;
static volatile bool _go, _done;

typedef struct entry { uint8_t task; const char *tag; long value; } entry_t;
static entry_t _trace[80];
static unsigned _n;

static void trace(uint8_t task, const char *tag, long value)
{
    if(_n < 80  &&  !_done)
    {
        _trace[_n].task = task; _trace[_n].tag = tag; _trace[_n].value = value;
        ++ _n;
    }
}

/** The ids of slot 1's ring from the head as decimal digits: {B, A, C} is 516. */
static long ring(void)
{
    long v = 0;
    const rtos_tcb_t *p = rtos_kernel_slotHead[1];
    do
    {
        v = v * 10 + p->id;
        p = p->pRqNext;
    }
    while(p != rtos_kernel_slotHead[1]);
    return v;
}

static const entry_t _expected[] =
{
    /* 1: S sleeps to tick 4; A holds M1 and sleeps to tick 2; B waits for M1; C ticks */
    { S, "phase", 1 },
    { A, "lockM1", 0 }, { A, "sleep", 0 },
    { B, "lockM1", 0 },
    { C, "spin", 0 },
    { A, "back", 2 }, { A, "ring", 16 },                /* woken boosted: ahead of C */
    { A, "unlockM1", 0 },
    { B, "gotM1", 2 }, { B, "ring", 516 },              /* handed over: ahead of A and C */
    { B, "unlockM1", 0 },
    { A, "cont", 2 },                                   /* the unlocker continues after the owner */
    { C, "spinEnd", 2 },
    { S, "wake", 4 }, { S, "contended1", 1 },
    /* 2: S sleeps to tick 8; A holds M1 and sleeps to tick 6; B holds M2 (ceiling 2) and ticks */
    { S, "phase", 2 },
    { A, "lockM1", 4 }, { A, "sleep", 4 },
    { B, "lockM2", 4 }, { B, "spin", 4 },
    { A, "back", 6 }, { A, "ring", 156 },               /* 3 ranks above 2 */
    { A, "unlockM1", 0 },
    { B, "spinEnd", 6 }, { B, "ring", 561 },            /* A lowered: behind B and C */
    { B, "unlockM2", 0 },
    { C, "run", 6 },
    { A, "cont", 6 },
    { S, "wake", 8 }, { S, "contended1", 1 }, { S, "contended2", 0 },
    /* 3: S sleeps to tick 12; A holds M1 and sleeps to tick 10; B holds M3 and ticks; X
       wakes at 11 and waits behind the ceiling; B's unlock: A at 3 runs before X at 2 */
    { S, "phase", 3 },
    { A, "lockM1", 8 }, { A, "sleep", 8 },
    { B, "lockM3", 8 }, { B, "spin", 8 },
    { B, "spinEnd", 11 }, { B, "ring", 516 },           /* A woken at 10 behind B (FIFO at equal rank), ahead of C */
    { B, "unlockM3", 0 },
    { A, "back", 11 }, { A, "ring", 165 },              /* A still at 3: ahead of X at 2 */
    { A, "unlockM1", 0 },
    { X, "run", 11 },                                   /* A lowered: now X, then the slot */
    { A, "cont", 11 },
    { C, "run", 11 },
    { B, "cont", 11 },
    { S, "wake", 12 },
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
    printf("%s: test_rrboost (%u entries, %u failures, %lu idle loops)\n", failures == 0 ? "PASS" : "FAIL",
           _n, failures, (unsigned long)_idleLoops);
    exit(failures == 0 ? 0 : 1);
}

void test_idleHook(void)
{
    if(_done) verify();
    if(++_idleLoops > 100000ul) { printf("FAIL: runaway\n"); verify(); }
    rtos_host_tick();
}

/* ---- the members ------------------------------------------------------------------- */

/** Block until the script's notification for the next phase. */
static void park(void)
{
    uint16_t v;
    (void)rtos_notifyWait(&v, RTOS_FOREVER);
}

/** Tick until \a _go, 20 ticks at most (a failing kernel would spin for ever). */
static void spin(uint8_t me)
{
    int i;
    trace(me, "spin", (long)rtos_tickCount);
    for(i = 0; i < 20  &&  !_go; ++i)
        rtos_host_tick();
    trace(me, _go ? "spinEnd" : "spinGaveUp", (long)rtos_tickCount);
}

static void memberA(void *arg)
{
    (void)arg;
    for(;;)
    {
        park();
        trace(A, "lockM1", (long)rtos_tickCount);
        rtos_mutexLock(&_m1);
        trace(A, "sleep", (long)rtos_tickCount);
        rtos_delay(1);                  /* blocking while holding: the fallback's case */
        trace(A, "back", (long)rtos_tickCount);
        trace(A, "ring", ring());
        if(_phase == 2)
            _go = true;                 /* B's spin ends when it gets the CPU back */
        trace(A, "unlockM1", 0);
        rtos_mutexUnlock(&_m1);
        trace(A, "cont", (long)rtos_tickCount);
    }
}

static void memberB(void *arg)
{
    (void)arg;
    for(;;)
    {
        park();
        if(_phase == 1)
        {
            trace(B, "lockM1", (long)rtos_tickCount);
            rtos_mutexLock(&_m1);
            trace(B, "gotM1", (long)rtos_tickCount);
            trace(B, "ring", ring());
            trace(B, "unlockM1", 0);
            rtos_mutexUnlock(&_m1);
            _go = true;                 /* C's spin ends when it gets the CPU back */
        }
        else if(_phase == 2)
        {
            trace(B, "lockM2", (long)rtos_tickCount);
            rtos_mutexLock(&_m2);
            spin(B);
            trace(B, "ring", ring());
            trace(B, "unlockM2", 0);
            rtos_mutexUnlock(&_m2);
        }
        else
        {
            trace(B, "lockM3", (long)rtos_tickCount);
            rtos_mutexLock(&_m3);
            trace(B, "spin", (long)rtos_tickCount);
            while(rtos_tickCount < 11)  /* until X has woken: A is queued at 3, X ready at 2 */
                rtos_host_tick();
            trace(B, "spinEnd", (long)rtos_tickCount);
            trace(B, "ring", ring());
            trace(B, "unlockM3", 0);
            rtos_mutexUnlock(&_m3);     /* A must run now, before X */
            trace(B, "cont", (long)rtos_tickCount);
        }
    }
}

static void taskX(void *arg)
{
    (void)arg;
    for(;;)
    {
        park();
        rtos_delay(2);                  /* started at tick 8: wakes at 11, with B at the ceiling */
        trace(X, "run", (long)rtos_tickCount);
    }
}

static void memberC(void *arg)
{
    (void)arg;
    for(;;)
    {
        park();
        if(_phase == 1)
            spin(C);
        else
            trace(C, "run", (long)rtos_tickCount);
    }
}

/* ---- the script ---------------------------------------------------------------------- */

static void wakeAll(uint8_t phase)
{
    _phase = phase;
    _go = false;
    trace(S, "phase", phase);
    if(phase == 3)
        rtos_notify(X, 1, RTOS_NOTIFY_SET);     /* X runs first (slot 2) and sleeps at once */
    rtos_notify(A, 1, RTOS_NOTIFY_SET);
    rtos_notify(B, 1, RTOS_NOTIFY_SET);
    rtos_notify(C, 1, RTOS_NOTIFY_SET);
}

static void script(void *arg)
{
    (void)arg;

    wakeAll(1);
    rtos_delay(3);                      /* the members tick to 2, idle to 4 */
    trace(S, "wake", (long)rtos_tickCount);
    trace(S, "contended1", rtos_mutexContended(&_m1));

    wakeAll(2);
    rtos_delay(3);
    trace(S, "wake", (long)rtos_tickCount);
    trace(S, "contended1", rtos_mutexContended(&_m1));
    trace(S, "contended2", rtos_mutexContended(&_m2));

    wakeAll(3);
    rtos_delay(3);
    trace(S, "wake", (long)rtos_tickCount);

    trace(S, "end", 0);
    _done = true;                       /* no more trace; the members are parked, idle verifies */
    for(;;)
        rtos_delay(100);
}

int main(void)
{
    rtos_init();
    rtos_createTask(A, memberA, NULL, _stackA, sizeof(_stackA));
    rtos_createTaskInSlot(B, 1, 0, memberB, NULL, _stackB, sizeof(_stackB));
    rtos_createTaskInSlot(C, 1, 0, memberC, NULL, _stackC, sizeof(_stackC));
    rtos_createTask(X, taskX, NULL, _stackX, sizeof(_stackX));
    rtos_createTask(S, script, NULL, _stackS, sizeof(_stackS));
    rtos_start();
    return 0;
}
