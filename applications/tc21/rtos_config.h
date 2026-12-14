#ifndef RTOS_CONFIG_INCLUDED
#define RTOS_CONFIG_INCLUDED
/**
 * @file rtos_config.h
 * Kernel configuration of test case tc21: the SMP kernel with affinity and tickless idle.
 */
#define RTOS_CFG_NUM_TASKS      3
#define RTOS_CFG_TICK_HZ        1000ul
#define RTOS_CFG_TICK_BITS      32
#define RTOS_CFG_STACK_CHECK    2
#define RTOS_CFG_ASSERT         1
#define RTOS_CFG_SMP            1
#define RTOS_CFG_SMP_AFFINITY   1
#define RTOS_CFG_TICKLESS       1
#endif  /* RTOS_CONFIG_INCLUDED */
