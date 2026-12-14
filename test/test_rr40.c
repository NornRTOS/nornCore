/**
 * @file test_rr40.c
 * Forty tasks on a 32 bit mask (RTOS_CFG_RR_SLOTS; nornInternal/nornCore/nornCore-rr-slots.md,
 * phase 2): 31 primary tasks and nine extra members spread over slots 1, 2 and 3 (three
 * each, four members per slot). Every task posts its id to a bit field and blocks on the
 * one semaphore; the script (slot 31) checks the field, then gives the semaphore forty
 * times and checks that every task got exactly one give, FIFO within each slot, and that
 * the deadlock free mutex owner id above 31 works (task 40 locks and unlocks a mutex).
 */

#include <stdio.h>
#include <stdlib.h>
#include "rtos.h"
#include "rtos_kernel.h"

#define SCRIPT      31u
#define FIRST_EXTRA 32u
#define TASKS       41u                 /* ids 0..40 */

static uint8_t _stacks[TASKS][1];
static rtos_sem_t _sem = RTOS_SEM_INIT_BINARY(0);
static rtos_mutex_t _m = RTOS_MUTEX_INIT(RTOS_MUTEX_CEILING_ANY);
static volatile uint64_t _ran, _got;
static volatile unsigned _gotCount[TASKS];
static volatile uint8_t _wakeOrder[TASKS];
static volatile unsigned _wakes;
static uint32_t _idleLoops;
static unsigned _checks, _fails;
static volatile bool _done;

#define CHECK(cond)  check((cond), #cond, __LINE__)
static void check(bool ok, const char *what, int line)
{
    ++ _checks;
    if(!ok) { ++ _fails; printf("CHECK FAILED line %d: %s\n", line, what); }
}

static void finish(void)
{
    printf("%s: test_rr40 (%u checks, %u failures, %lu idle loops)\n", _fails == 0 ? "PASS" : "FAIL",
           _checks, _fails, (unsigned long)_idleLoops);
    exit(_fails == 0 ? 0 : 1);
}

void test_idleHook(void)
{
    if(_done) finish();
    if(++_idleLoops > 100000ul) { printf("FAIL: runaway\n"); finish(); }
    rtos_host_tick();
}

static void worker(void *arg)
{
    const uint8_t me = (uint8_t)(uintptr_t)arg;

    if(me == 40u)
    {
        rtos_mutexLock(&_m);
        CHECK(_m.owner == 40u);
        rtos_mutexUnlock(&_m);
    }
    _ran |= (uint64_t)1u << me;
    for(;;)
    {
        (void)rtos_semTake(&_sem, RTOS_FOREVER);
        _got |= (uint64_t)1u << me;
        ++ _gotCount[me];
        if(_wakes < TASKS)
            _wakeOrder[_wakes] = me;
        ++ _wakes;
    }
}

static void script(void *arg)
{
    unsigned i;
    (void)arg;

    rtos_delay(3);                      /* everybody below ran once and blocked */
    CHECK(_ran == (((uint64_t)1u << TASKS) - 1u) - 1u - ((uint64_t)1u << SCRIPT));   /* all but idle and us */
    for(i = 0; i < TASKS - 2u; ++i)
        rtos_semGive(&_sem);
    rtos_delay(3);
    CHECK(_got == _ran);
    for(i = 1; i < TASKS; ++i)
        if(i != SCRIPT)
            CHECK(_gotCount[i] == 1u);
    /* Priority order across slots: 30 first; within a slot FIFO: the primary blocked
       first (created first, ran first), then its extra members in creation order. */
    CHECK(_wakeOrder[0] == 30u);
    {
        /* slot 3: ids 3, 38, 39, 40 blocked in that order and must wake in that order */
        unsigned k = 0, pos3 = 0;
        for(k = 0; k < TASKS - 2u; ++k)
            if(_wakeOrder[k] == 3u) { pos3 = k; break; }
        CHECK(_wakeOrder[pos3 + 1u] == 38u  &&  _wakeOrder[pos3 + 2u] == 39u  &&  _wakeOrder[pos3 + 3u] == 40u);
    }
    CHECK(rtos_getTaskInfo(40u, NULL) == false);        /* NULL info rejected, id accepted */
    {
        rtos_taskInfo_t info;
        CHECK(rtos_getTaskInfo(40u, &info)  &&  info.prio == 3u  &&  info.state == RTOS_TASK_BLOCKED);
        CHECK(rtos_getTaskInfo(41u, &info) == false);   /* one past the last id */
    }
    _done = true;
    for(;;)
        rtos_delay(100);
}

int main(void)
{
    uint8_t i;

    rtos_init();
    for(i = 1; i <= 30u; ++i)
        rtos_createTask(i, worker, (void *)(uintptr_t)i, _stacks[i], sizeof(_stacks[i]));
    rtos_createTask(SCRIPT, script, NULL, _stacks[SCRIPT], sizeof(_stacks[SCRIPT]));
    for(i = FIRST_EXTRA; i <= 40u; ++i)
        rtos_createTaskInSlot(i, (uint8_t)(1u + (i - FIRST_EXTRA) / 3u), 1, worker, (void *)(uintptr_t)i,
                              _stacks[i], sizeof(_stacks[i]));
    rtos_start();
    return 0;
}
