#ifndef RTOS_CONFIG_INCLUDED
#define RTOS_CONFIG_INCLUDED
/* test_smpstart: a task started at run time (RTOS_CFG_DYNAMIC_TASKS) on the SMP kernel must
   reach the free core by itself (nornInternal/nornCore/nornCore-rr-slots.md, 19.1). */
#define RTOS_CFG_NUM_TASKS      3
#define RTOS_CFG_TICK_HZ        1000ul
#define RTOS_CFG_TICK_BITS      32
#define RTOS_CFG_EVT_BITS       16
#define RTOS_CFG_STACK_CHECK    0
#define RTOS_CFG_IDLE_SLEEP     1
#define RTOS_CFG_ASSERT         1
#define RTOS_CFG_DYNAMIC_TASKS  1
#define RTOS_HOST_CORES         2
#define RTOS_CFG_SMP            1
#define RTOS_CFG_SMP_AFFINITY   1
#endif  /* RTOS_CONFIG_INCLUDED */
