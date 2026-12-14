/**
 * @file tc25_flash.c
 * Test case 25: hal/flash.h on one core (blackpill_f401_plan.md step 4), two boots.
 *
 * Boot 1: block 1 is saved in RAM that survives the restart (RTOS_PORT_NOINIT, with a
 * checksum); then ROUNDS times: erase block 1 and read it back as 0xFF, write a pattern
 * in pieces of 4, 12, 256 bytes and the rest (one from a misaligned source buffer), read
 * it back. Around every erase the tick count and the microseconds are compared: the
 * flash stalls the chip, the ticks of that time must be caught up afterwards. The
 * refusals: a misaligned address or length, a read or write past the area, block 2.
 * Block 0 must not change. Then a last pattern and a restart (rtos_port_reset).
 * Boot 2: the pattern must be in block 1 still; the saved block is written back.
 *
 * Prints (boot 2 repeats boot 1's figures)
 *     tc25 boot 1 block=16384 rounds=3 erase_ms=242/250 write_ms=180 tick_lag_ms=0
 *     tc25 boot 2 block=16384 rounds=3 erase_ms=242/250 write_ms=180 tick_lag_ms=0
 *     tc25 boot 2 pattern kept, block 1 restored
 *     RESULT tc25 PASS
 */
#include <string.h>
#include "rtos.h"
#include "uart.h"
#include "flash.h"
#include "testresult.h"

#define TASK_TEST   1
#define BLOCK       HAL_FLASH_BLOCK_SIZE
#define ROUNDS      3
#define CHUNK       256u
#define MAGIC       0x7C25F1A5ul
#define LAST_SEED   0x5EEDu

RTOS_STACK(_stack, RTOS_STACK_LARGE);

static uint32_t _magic RTOS_PORT_NOINIT;
static uint32_t _stage RTOS_PORT_NOINIT;      /* 1: the restart of boot 1 is next */
static uint32_t _savedSum RTOS_PORT_NOINIT;
static uint32_t _failuresBefore RTOS_PORT_NOINIT;
static uint32_t _report[4] RTOS_PORT_NOINIT;   /* boot 1's figures, printed again by boot 2 */
static uint8_t _saved[BLOCK] RTOS_PORT_NOINIT __attribute__((aligned(4)));
static uint8_t _chunk[CHUNK + 4] __attribute__((aligned(4)));

static uint32_t sum(const uint8_t *p, uint32_t n)
{
    uint32_t s = 0x811C9DC5ul;                  /* FNV-1a */
    while(n-- > 0)
        s = (s ^ *p++) * 16777619ul;
    return s;
}

static uint8_t patternByte(uint32_t seed, uint32_t i)
{
    return (uint8_t)((i * 31u + seed + (i >> 8)) ^ (seed >> 3));
}

static uint32_t areaSum(uint32_t addr, uint32_t n)
{
    uint32_t s = 0x811C9DC5ul, i;
    while(n > 0)
    {
        const uint32_t take = n < CHUNK ? n : CHUNK;
        (void)hal_flashRead(addr, _chunk, take);
        for(i = 0; i < take; ++i)
            s = (s ^ _chunk[i]) * 16777619ul;
        addr += take;
        n -= take;
    }
    return s;
}

static bool blockIs(uint32_t seed, bool erased)
{
    uint32_t off, i;
    for(off = 0; off < BLOCK; off += CHUNK)
    {
        if(!hal_flashRead(BLOCK + off, _chunk, CHUNK))
            return false;
        for(i = 0; i < CHUNK; ++i)
            if(_chunk[i] != (erased ? 0xFFu : patternByte(seed, off + i)))
                return false;
    }
    return true;
}

/** Block 1 with the pattern, in pieces of 4, 12, 256 and the rest, the 12 from a source
    one byte off a word boundary. */
static bool writePattern(uint32_t seed)
{
    static const uint32_t pieces[] = { 4u, 12u, 256u };
    uint32_t off = 0, p = 0, i;
    bool ok = true;
    while(off < BLOCK  &&  ok)
    {
        uint32_t take = p < 3u ? pieces[p] : CHUNK;
        uint8_t *src = p == 1u ? &_chunk[1] : _chunk;
        if(take > BLOCK - off)
            take = BLOCK - off;
        for(i = 0; i < take; ++i)
            src[i] = patternByte(seed, off + i);
        ok = hal_flashWrite(BLOCK + off, src, take);
        off += take;
        ++ p;
    }
    return ok;
}

/** An erase of block 1 timed in microseconds, and how far the tick count fell behind
    over it (0 when the port caught it up). */
static bool eraseTimed(uint32_t *pUs, uint32_t *pLagMs)
{
    const rtos_tick_t t0 = rtos_getTick();
    const uint32_t u0 = rtos_getTimeUs();
    const bool ok = hal_flashEraseBlock(1);
    uint32_t us, ticks;
    rtos_delay(2);                              /* a tick boundary or two after the stall */
    us = rtos_getTimeUs() - u0;
    ticks = (uint32_t)(rtos_getTick() - t0);
    *pUs = us;
    *pLagMs = us / 1000u > ticks + 1u ? us / 1000u - ticks : 0u;
    return ok;
}

/** Boot 1's figures; boot 2 prints them again, since a host that is still enumerating
    the USB console while boot 1 stalls the chip may never see boot 1's lines. */
static void printReport(uint8_t boot)
{
    uart_puts("tc25 boot ");         uart_putU32(boot);
    uart_puts(" block=");            uart_putU32(BLOCK);
    uart_puts(" rounds=");           uart_putU32(ROUNDS);
    uart_puts(" erase_ms=");         uart_putU32(_report[0]);
    uart_putc('/');                  uart_putU32(_report[1]);
    uart_puts(" write_ms=");         uart_putU32(_report[2]);
    uart_puts(" tick_lag_ms=");      uart_putU32(_report[3]);
    uart_puts("\r\n");
}

static void bootOne(void)
{
    uint32_t round, eraseMin = 0xFFFFFFFFul, eraseMax = 0, writeUs = 0, lagMax = 0;
    uint32_t block0;
    uint8_t four[4] = { 0, 0, 0, 0 };

    (void)hal_flashRead(BLOCK, _saved, BLOCK);
    _savedSum = sum(_saved, BLOCK);
    block0 = areaSum(0, BLOCK);

    for(round = 0; round < ROUNDS; ++round)
    {
        uint32_t us, lag, w0;
        tc_expect("erase", eraseTimed(&us, &lag));
        tc_expect("erased", blockIs(0, true));
        if(us < eraseMin) eraseMin = us;
        if(us > eraseMax) eraseMax = us;
        if(lag > lagMax) lagMax = lag;
        w0 = rtos_getTimeUs();
        tc_expect("write", writePattern(round));
        writeUs = rtos_getTimeUs() - w0;
        tc_expect("verify", blockIs(round, false));
    }

    tc_expect("misaligned addr refused", !hal_flashWrite(BLOCK + 2u, four, 4));
    tc_expect("misaligned length refused", !hal_flashWrite(BLOCK, four, 3));
    tc_expect("write past refused", !hal_flashWrite(2u * BLOCK - 4u + 4u, four, 4));
    tc_expect("read past refused", !hal_flashRead(2u * BLOCK - 2u, four, 4));
    tc_expect("block 2 refused", !hal_flashEraseBlock(2));
    tc_expect("block 0 untouched", areaSum(0, BLOCK) == block0);
    tc_expectRange("tick lag ms", lagMax, 0, 1);

    _report[0] = eraseMin / 1000u;
    _report[1] = eraseMax / 1000u;
    _report[2] = writeUs / 1000u;
    _report[3] = lagMax;
    printReport(1);

    {
        uint32_t us, lag;
        tc_expect("last erase", eraseTimed(&us, &lag));
        tc_expect("last write", writePattern(LAST_SEED));
    }
    _failuresBefore = tc_failures;
    _stage = 1;
    _magic = MAGIC;
    uart_puts("restart\r\n");
    uart_flush();
    rtos_delay(RTOS_MS(50));
    rtos_port_reset();
}

static void bootTwo(void)
{
    uint32_t us, lag;
    tc_failures = (uint8_t)_failuresBefore;
    _stage = 0;
    _magic = 0;
    tc_expect("pattern kept over the restart", blockIs(LAST_SEED, false));
    tc_expect("saved copy intact", sum(_saved, BLOCK) == _savedSum);
    tc_expect("restore erase", eraseTimed(&us, &lag));
    tc_expect("restore write", hal_flashWrite(BLOCK, _saved, BLOCK));
    tc_expect("restored", areaSum(BLOCK, BLOCK) == _savedSum);
    printReport(2);
    uart_puts("tc25 boot 2 pattern kept, block 1 restored\r\n");
    tc_finish("tc25");
}

static void task(void *arg)
{
    (void)arg;
    rtos_delay(RTOS_MS(1500));                  /* a USB console's host opens the port first */
    if(_magic == MAGIC  &&  _stage == 1)
        bootTwo();
    else
        bootOne();
}

int main(void)
{
    uart_init(115200);
    rtos_init();
    uart_puts("\r\nnornOS " RTOS_VERSION " tc25_flash\r\n");
    tc_expect("flash init", hal_flashInit());
    rtos_createTask(TASK_TEST, task, NULL, _stack, sizeof(_stack));
    rtos_start();
    return 0;
}
