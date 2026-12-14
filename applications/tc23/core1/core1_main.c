/**
 * @file core1_main.c
 * tc23's core 1: says hello over the link, then reads an address it may not read, in task
 * context: on the Cortex-M one nothing answers at (a precise BusFault), on the ESP32
 * address 0 (LoadProhibited). The port writes the record of the fault into the shared
 * window (hal/amp.h) and stops.
 */
#if defined(__XTENSA__)
# define FAULT_ADDR     0x00000000ul
#else
# define FAULT_ADDR     0xF0000000ul
#endif
#include "rtos.h"
#include "amp.h"

#define TASK_FAULT      1

static uint8_t _stack[2u * RTOS_PORT_MIN_STACK];

static void taskFault(void *arg)
{
    amp_msg_t m = { { 0x4E4F524Eul, 0, 0, 0 } };        /* "NORN": alive */
    volatile uint32_t v;
    (void)arg;
    while(!amp_send(&m))
        rtos_delay(1);
    rtos_delay(RTOS_MS(50));
    v = *(volatile uint32_t *)FAULT_ADDR;               /* BusFault with BFAR, or LoadProhibited with EXCVADDR */
    (void)v;
    for(;;)
        rtos_delay(RTOS_MS(1000));                      /* not reached */
}

int main(void)
{
    rtos_init();
    rtos_createTask(TASK_FAULT, taskFault, NULL, _stack, sizeof(_stack));
    amp_init();
    rtos_start();
    return 0;
}
