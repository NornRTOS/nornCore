/**
 * @file test_apirr.c
 * test_api, the host API contract test, built with RTOS_CFG_RR_SLOTS (test_apirr/rtos_config.h):
 * task ids and slots are separate fields, the mutex owner and every panic name the task
 * by id, and rtos_init passes the second configuration word. No extra members yet
 * (nornInternal/nornCore/nornCore-rr-slots.md, phase 1): every contract of the one task
 * per slot kernel must hold unchanged.
 */
#include "test_api.c"
