/**
 * @file tc20_flash_smp.c
 * Test case 20: hal/flash.h in an SMP build (RTOS_CFG_SMP) on the Pico 2 W. Core 1 runs
 * a task that enters and leaves critical sections back to back, so that it is nearly
 * always waiting for the kernel lock when core 0 asks it to park; a middle task sleeps
 * a tick at a time on any core (IPIs, switches); core 0 erases, writes and verifies
 * block 1 round after round and checks after every round that core 1 made progress.
 * Without the lock wait answering the stall bell (rtos_port_lockSpin) the first round
 * deadlocks: core 0 holds the lock and waits for core 1 to park, core 1 is masked and
 * waits for the lock (found 2026-12-09). Both blocks are saved first and written back
 * at the end, so a nornStore in the area survives the test. One erase is done from
 * main, before rtos_start, with core 1 not yet running: the stall must not wait then.
 *
 * Prints
 *     tc20 rounds=10 stalls=174 erase_ms=330 write_ms=384 spins=... core0/1=0/... mids=...
 *     RESULT tc20 PASS
 */
#include <string.h>
#include "rtos.h"
#include "uart.h"
#include "flash.h"
#include "testresult.h"

#define TASK_SPIN   1
#define TASK_MID    2
#define TASK_FLASH  3
#define BLOCK       HAL_FLASH_BLOCK_SIZE
#define ROUNDS      10

RTOS_STACK(_stackSpin, RTOS_STACK_DEFAULT);
RTOS_STACK(_stackMid, RTOS_STACK_DEFAULT);
RTOS_STACK(_stackFlash, RTOS_STACK_LARGE);

static volatile uint32_t _spins, _spinCore[RTOS_PORT_CORES], _mids;
static uint8_t _saved[2][BLOCK];
static uint8_t _buf[BLOCK];

static void spin(void *arg)
{
    (void)arg;
    for(;;)
    {
        const rtos_port_cs_t cs = rtos_port_enterCritical();
        ++ _spins;
        ++ _spinCore[rtos_port_coreId()];
        rtos_port_exitCritical(cs);
    }
}

static void mid(void *arg)
{
    (void)arg;
    for(;;)
    {
        ++ _mids;
        rtos_delay(1);
    }
}

static bool verifyPattern(uint32_t seed)
{
    uint32_t i;
    memset(_buf, 0, BLOCK);
    if(!hal_flashRead(BLOCK, _buf, BLOCK))
        return false;
    for(i = 0; i < BLOCK; ++i)
        if(_buf[i] != (uint8_t)(i * 7u + seed))
            return false;
    return true;
}

static bool verifyErased(uint32_t block)
{
    uint32_t i;
    memset(_buf, 0, BLOCK);
    if(!hal_flashRead(block * BLOCK, _buf, BLOCK))
        return false;
    for(i = 0; i < BLOCK; ++i)
        if(_buf[i] != 0xFFu)
            return false;
    return true;
}

static void flashTask(void *arg)
{
    uint32_t round, i, t0, tErase = 0, tWrite = 0, spinsBefore, stalls = 0;
    (void)arg;
    for(round = 0; round < ROUNDS; ++round)
    {
        spinsBefore = _spins;
        t0 = rtos_getTick();
        tc_expect("erase 1", hal_flashEraseBlock(1));
        tErase += rtos_getTick() - t0;
        tc_expect("erased", verifyErased(1));
        for(i = 0; i < BLOCK; ++i)
            _buf[i] = (uint8_t)(i * 7u + round);
        t0 = rtos_getTick();
        tc_expect("write 1", hal_flashWrite(BLOCK, _buf, BLOCK));
        tWrite += rtos_getTick() - t0;
        tc_expect("pattern", verifyPattern(round));
        stalls += 1u + BLOCK / 256u;
        rtos_delay(RTOS_MS(5));
        tc_expect("core 1 alive", _spins != spinsBefore);
    }
    /* Put both blocks back as they were. */
    tc_expect("erase 0", hal_flashEraseBlock(0));
    tc_expect("restore 0", hal_flashWrite(0, _saved[0], BLOCK));
    tc_expect("erase 1", hal_flashEraseBlock(1));
    tc_expect("restore 1", hal_flashWrite(BLOCK, _saved[1], BLOCK));
    tc_expect("read 0", hal_flashRead(0, _buf, BLOCK)  &&  memcmp(_buf, _saved[0], BLOCK) == 0);
    tc_expect("read 1", hal_flashRead(BLOCK, _buf, BLOCK)  &&  memcmp(_buf, _saved[1], BLOCK) == 0);
    tc_expect("spin task on core 1 only", _spinCore[0] == 0  &&  _spinCore[1] != 0);
    tc_expect("mid ran", _mids > 50);

    uart_puts("tc20 rounds=");    uart_putU32(ROUNDS);
    uart_puts(" stalls=");           uart_putU32(stalls + 4u);
    uart_puts(" erase_ms=");         uart_putU32(tErase);
    uart_puts(" write_ms=");         uart_putU32(tWrite);
    uart_puts(" spins=");            uart_putU32(_spins);
    uart_puts(" core0/1=");          uart_putU32(_spinCore[0]); uart_putc('/'); uart_putU32(_spinCore[1]);
    uart_puts(" mids=");             uart_putU32(_mids);
    uart_puts("\r\n");
    tc_finish("tc20");
}

int main(void)
{
    uart_init(UART_BAUD_DEFAULT);
    uart_puts("\r\nnornOS " RTOS_VERSION " tc20_flash_smp\r\n");

    tc_expect("init", hal_flashInit());
    tc_expect("save 0", hal_flashRead(0, _saved[0], BLOCK));
    tc_expect("save 1", hal_flashRead(BLOCK, _saved[1], BLOCK));
    tc_expect("erase before start", hal_flashEraseBlock(1));   /* core 1 not running: the stall must not wait */
    tc_expect("erased before start", verifyErased(1));

    rtos_init();
    rtos_createTask(TASK_SPIN,  spin,      NULL, _stackSpin,  sizeof(_stackSpin));
    rtos_createTask(TASK_MID,   mid,       NULL, _stackMid,   sizeof(_stackMid));
    rtos_createTask(TASK_FLASH, flashTask, NULL, _stackFlash, sizeof(_stackFlash));
    rtos_setAffinity(TASK_SPIN, 1u << 1);
    rtos_setAffinity(TASK_FLASH, 1u);
    rtos_start();
    return 0;
}
