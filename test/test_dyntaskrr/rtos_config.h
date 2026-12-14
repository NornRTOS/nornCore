#ifndef RTOS_CONFIG_INCLUDED
#define RTOS_CONFIG_INCLUDED
/* test_dyntask with RTOS_CFG_RR_SLOTS (nornInternal/nornCore/nornCore-rr-slots.md, phases 1
   and 9): three extra ids (4 to 6), groups of three at most. */
#define RTOS_CFG_RR_SLOTS        1
#define RTOS_CFG_NUM_TASKS       3
#define RTOS_CFG_NUM_EXTRA_TASKS 3
#define RTOS_CFG_RR_MAX_GROUP    3
#define RTOS_CFG_STACK_CHECK    1       /* the fill: a refused start must not write the stack */
#define RTOS_CFG_DYNAMIC_TASKS  1
#define RTOS_CFG_WATCHDOG       1
#define RTOS_CFG_IDLE_HOOK      test_idleHook
void test_idleHook(void);
#endif  /* RTOS_CONFIG_INCLUDED */
