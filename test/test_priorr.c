/**
 * @file test_priorr.c
 * test_prio, the scheduler against mutex ceilings, built with RTOS_CFG_RR_SLOTS
 * (test_priorr/rtos_config.h): the mutex owner is a task id, the ceiling checks compare
 * slots; with one task per slot both are the same number and every scenario must trace
 * as before (nornInternal/nornCore/nornCore-rr-slots.md, phase 1).
 */
#include "test_prio.c"
