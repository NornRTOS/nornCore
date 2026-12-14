#ifndef RTOS_CONFIG_INCLUDED
#define RTOS_CONFIG_INCLUDED
/**
 * @file rtos_config.h
 * Kernel configuration of tc12 (stack under preemption at call depth, four phases).
 */
#if defined(TC12_START) && TC12_START    /* -DTC12_START=1: a task starts and reaps a task under the probe */
# define RTOS_CFG_NUM_TASKS     8
# define RTOS_CFG_DYNAMIC_TASKS 1
#else
# define RTOS_CFG_NUM_TASKS     6
#endif
#ifndef RTOS_CFG_TICK_HZ
# define RTOS_CFG_TICK_HZ       1000ul
#endif
#define RTOS_CFG_TICK_BITS      32
#define RTOS_CFG_EVT_BITS       16
#define RTOS_CFG_STACK_CHECK    1
#define RTOS_CFG_IDLE_SLEEP     1
#define RTOS_CFG_ASSERT         1
#define RTOS_CFG_RUNTIME_STATS  1
#endif  /* RTOS_CONFIG_INCLUDED */
