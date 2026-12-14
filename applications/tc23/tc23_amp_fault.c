/**
 * @file tc23_amp_fault.c
 * Test case 23: the fault record of core 1 in an AMP build (hal/amp.h). Core 1
 * (core1/core1_main.c) sends one message and then reads from an address it may not, in
 * task context. Its port writes the record into the shared window and halts; core 0 waits
 * for the record (amp_coreFault) and checks it: core 1, the cause (Cortex-M: 5, BusFault;
 * Xtensa: 28, LoadProhibited), the faulting address (BFAR / EXCVADDR), the PC inside core
 * 1's code window and the stack pointer in its RAM. Pico 2 W and ESP32 (port/CONTRACT.md,
 * AMP). The ESP32's core 1 also prints its fault on the shared console.
 *
 * Prints
 *     tc23 hello=1 fault after 52 ms: core 1 cause 5 pc 0x2006.... lr ... bfar 0xF0000000 sp 0x2007....
 *     RESULT tc23 PASS
 */

#include "rtos.h"
#include "uart.h"
#include "amp.h"
#include "testresult.h"

#define TASK_MAIN       1
#if defined(__XTENSA__)
# define EXP_CAUSE      28ul                    /* LoadProhibited */
# define EXP_ADDR       0x00000000ul
# define CODE_LO        SOC_CORE1_IRAM_START
# define CODE_HI        SOC_CORE1_IRAM_END
# define RAM_LO         SOC_CORE1_DRAM_START
# define RAM_HI         SOC_CORE1_DRAM_END
#else
# define EXP_CAUSE      5ul                     /* BusFault */
# define EXP_ADDR       0xF0000000ul
# define CODE_LO        0x20060000ul
# define CODE_HI        0x20070000ul
# define RAM_LO         0x20000000ul
# define RAM_HI         0x20082000ul
#endif

RTOS_STACK(_stack, RTOS_STACK_DEFAULT);

static void putHex32(uint32_t v)
{
    uint8_t i;
    uart_puts("0x");
    for(i = 0; i < 4; ++i)
        uart_putHex8((uint8_t)(v >> (24 - 8 * i)));
}

static void taskMain(void *arg)
{
    amp_msg_t m;
    amp_fault_t f;
    bool hello, got = false;
    uint32_t t0, waited = 0;
    (void)arg;

    hello = amp_receive(&m, RTOS_MS(500))  &&  m.w[0] == 0x4E4F524Eul;
    tc_expect("core 1 said hello over the link", hello);
    tc_expect("no record before the fault", !amp_coreFault(&f));
    t0 = rtos_getTick();
    while(!got  &&  rtos_getTick() - t0 < RTOS_MS(1000))
    {
        rtos_delay(RTOS_MS(2));
        got = amp_coreFault(&f);
    }
    waited = rtos_getTick() - t0;
    tc_expect("the record arrived", got);
    if(got)
    {
        tc_expect("core 1", f.core == 1);
        tc_expect("the load fault's cause", f.cause == EXP_CAUSE);
        tc_expect("the faulting address recorded", f.bfar == EXP_ADDR);
        tc_expect("pc in core 1's code", f.pc >= CODE_LO  &&  f.pc < CODE_HI);
        tc_expect("sp in core 1's RAM", f.sp >= RAM_LO  &&  f.sp < RAM_HI);
        tc_expect("record cleared by the read", !amp_coreFault(&f));
    }
    tc_expectRange("fault after the hello", waited, 30, 300);

    uart_puts("tc23 hello=");  uart_putU32(hello);
    uart_puts(" fault after "); uart_putU32(waited); uart_puts(" ms: core "); uart_putU32(f.core);
    uart_puts(" cause ");      uart_putU32(f.cause);
    uart_puts(" pc ");         putHex32(f.pc);
    uart_puts(" lr ");         putHex32(f.lr);
    uart_puts(" bfar ");       putHex32(f.bfar);
    uart_puts(" sp ");         putHex32(f.sp);
    uart_puts("\r\n");
    tc_finish("tc23");
}

int main(void)
{
    uart_init(UART_BAUD_DEFAULT);
    uart_puts("\r\nnornOS " RTOS_VERSION " tc23_amp_fault\r\n");

    rtos_init();
    rtos_createTask(TASK_MAIN, taskMain, NULL, _stack, sizeof(_stack));
    amp_init();                         /* starts core 1 */
    rtos_start();
    return 0;
}
