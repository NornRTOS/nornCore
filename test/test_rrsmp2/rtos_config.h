#ifndef RTOS_CONFIG_INCLUDED
#define RTOS_CONFIG_INCLUDED
/* test_rrsmp: slots with several members on the SMP kernel, 2 host cores
   (nornInternal/nornCore/nornCore-rr-slots.md, phase 3). Three slots, three extra members. */
#define RTOS_CFG_DYNAMIC_TASKS 1      /* F is started, exited, reaped and started again */
#define RTOS_CFG_RR_SLOTS        1
#define RTOS_CFG_NUM_TASKS       3
#define RTOS_CFG_NUM_EXTRA_TASKS 4      /* B, C, E and F, the member started at run time */
#define RTOS_CFG_RR_MAX_GROUP    4
#define RTOS_CFG_TICK_HZ         1000ul
#define RTOS_CFG_TICK_BITS       32
#define RTOS_CFG_EVT_BITS        16
#define RTOS_CFG_STACK_CHECK     0
#define RTOS_CFG_IDLE_SLEEP      1
#define RTOS_CFG_ASSERT          1
#define RTOS_CFG_RUNTIME_STATS   2      /* the contended counters and rtos_mutexCores */
#define RTOS_CFG_IDLE_HOOK       test_idleHook
#define RTOS_HOST_CORES          2
#define RTOS_CFG_SMP             1
#define RTOS_CFG_SMP_AFFINITY    1
void test_idleHook(void);
#endif  /* RTOS_CONFIG_INCLUDED */
