/**
 * @file test_dyntaskrr.c
 * test_dyntask, the dynamic task API, built with RTOS_CFG_RR_SLOTS (test_dyntaskrr/rtos_config.h):
 * the mutex count per task is shared by the two options, the watchdog forgets a task by
 * id, and rtos_startTask takes a slot (nornInternal/nornCore/nornCore-rr-slots.md, phase 1).
 */
#include "test_dyntask.c"
