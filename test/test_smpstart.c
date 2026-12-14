/**
 * @file test_smpstart.c
 * A task started while the system runs (rtos_startTask, RTOS_CFG_DYNAMIC_TASKS) on the SMP
 * kernel (two host cores) must reach a free core by itself, like any wake-up: the kick in
 * taskSetup. S, pinned to core 0 and above W, starts W, allowed on core 1 only, and then
 * spins without blocking: nothing else switches anywhere, so only the kick can tell core 1.
 * W runs once on core 1 and parks. S checks that it ran before S blocked. With
 * RTOS_CFG_RR_SLOTS the same for a member started with rtos_startTaskInSlot into W's slot.
 * (nornInternal/nornCore/nornCore-rr-slots.md, 19.1)
 */

#include <stdio.h>
#include <stdlib.h>
#include "rtos.h"
#include "rtos_kernel.h"

#define W   1u                          /* started at run time, core 1 */
#define S   3u                          /* the starter, core 0 */
#if RTOS_CFG_RR_SLOTS
# define M  4u                          /* W's slot member, started at run time too */
#endif

static uint8_t _stackS[16], _stackW[16], _stackM[16];
static volatile uint32_t _runs[RTOS_NUM_TASKS], _core[RTOS_NUM_TASKS];
static unsigned _checks, _fails;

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

static void spin(unsigned long n)
{
    volatile unsigned long k = n;
    while(k-- > 0)
        ;
}

static void started(void *arg)
{
    const uint8_t me = (uint8_t)(uintptr_t)arg;
    _core[me] = rtos_port_coreId();
    (void)__atomic_add_fetch(&_runs[me], 1u, __ATOMIC_RELAXED);
    rtos_delay(RTOS_FOREVER);
}

static void starter(void *arg)
{
    (void)arg;
    while(rtos_kernel_coresUp != RTOS_PORT_CORES)      /* core 1 in its idle loop: its start-up pick is over */
        spin(1000ul);
    rtos_setAffinity(W, 1u << 1);                       /* the slot's, before anything runs in it */
    CHECK(rtos_startTask(W, started, (void *)(uintptr_t)W, _stackW, sizeof _stackW) == RTOS_OK);
    spin(3000000ul);                                    /* milliseconds; S never blocks here */
    CHECK(_runs[W] == 1u);                              /* W ran on core 1 while S spun on core 0 */
    CHECK(_core[W] == 1u);
#if RTOS_CFG_RR_SLOTS
    CHECK(rtos_startTaskInSlot(M, W, 2, started, (void *)(uintptr_t)M, _stackM, sizeof _stackM) == RTOS_OK);
    spin(3000000ul);
    CHECK(_runs[M] == 1u);
    CHECK(_core[M] == 1u);
#endif
    printf("%s: test_smpstart (%u checks, %u failures)\n", _fails == 0 ? "PASS" : "FAIL", _checks, _fails);
    exit(_fails == 0 ? 0 : 1);
}

int main(void)
{
    rtos_init();
    (void)_stackM;
    rtos_createTask(S, starter, NULL, _stackS, sizeof _stackS);
    rtos_setAffinity(S, 1u);
    rtos_start();
    return 0;
}
