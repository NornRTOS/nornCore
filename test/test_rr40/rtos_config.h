#ifndef RTOS_CONFIG_INCLUDED
#define RTOS_CONFIG_INCLUDED
/* test_rr40: more than 31 tasks (nornInternal/nornCore/nornCore-rr-slots.md, phase 2): 31
   slots and nine extra members, 40 tasks in all. */
#define RTOS_CFG_RR_SLOTS        1
#define RTOS_CFG_NUM_TASKS       31
#define RTOS_CFG_NUM_EXTRA_TASKS 9
#define RTOS_CFG_STACK_CHECK     0
#define RTOS_CFG_ASSERT          1
#define RTOS_CFG_IDLE_HOOK       test_idleHook
void test_idleHook(void);
#endif  /* RTOS_CONFIG_INCLUDED */
