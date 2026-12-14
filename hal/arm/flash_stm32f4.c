/**
 * @file flash_stm32f4.c
 * The hal/flash.h area on the STM32F4: sectors 1 and 2 of the internal flash, 16 KB each
 * from 0x08004000 (HAL_FLASH_BASE), through the flash interface's own registers (RM0368
 * 3.5 to 3.8): unlock with the two keys, then a sector erase (SER, SNB, STRT) or word
 * programming (PG, 32 bit parallelism for the board's 3.3 V), BSY polled, the error flags
 * read and cleared, the interface locked again.
 *
 * The bank is the one the code runs from: the chip stalls every read of it while an
 * erase or a program operation runs, instruction fetches included (no fault, a stalled
 * bus). Running the sequence from SRAM would change nothing unless the vector table and
 * every handler were there too, so it stays in flash and the stall is accepted
 * (blackpill_f401_plan.md step 4): an erase stops the chip for a quarter to half a second
 * (measured by tc25), a word for some microseconds. Every operation is inside the
 * kernel's critical section, so one caller at a time is in here and nothing of the kernel
 * level runs into the stall; the tick is caught up afterwards from TIM5 (soc_stm32f4.c).
 * The ART data cache may hold the old bytes of a page that was erased or programmed: it
 * is reset after each operation (RM0368 3.5.2). Reads are plain loads.
 */

#include <string.h>
#include "flash.h"
#include "rtos.h"

#if defined(PORT_SOC_STM32F4) && !defined(PORT_SOC_STM32F4_QEMU)

#define AREA_SIZE       ((uint32_t)HAL_FLASH_BLOCKS * HAL_FLASH_BLOCK_SIZE)
#define CHUNK           64u                 /* words programmed per critical section */
#define ERASE_LIMIT_US  2000000ul           /* RM0368 / datasheet: 500 ms at most for 16 KB */
#define WORD_LIMIT_US   1000ul              /* 100 us at most */

static int _lastResult;

int hal_flashLastResult(void) { return _lastResult; }

/** BSY gone within the limit, and the error flags: 0 done, 1 an error flag, 2 timeout. */
static int waitDone(uint32_t limitUs)
{
    const uint32_t t0 = soc_nowUs();
    uint32_t sr;
    while((sr = FLASH_SR) & FLASH_SR_BSY)
        if((uint32_t)(soc_nowUs() - t0) > limitUs)
            return 2;
    FLASH_SR = sr & (FLASH_SR_ERRORS | FLASH_SR_EOP);   /* write 1 to clear */
    return (sr & FLASH_SR_ERRORS) != 0 ? 1 : 0;
}

static void unlock(void)
{
    if(FLASH_CR & FLASH_CR_LOCK)
    {
        FLASH_KEYR = FLASH_KEY1;
        FLASH_KEYR = FLASH_KEY2;
    }
    FLASH_SR = FLASH_SR_ERRORS | FLASH_SR_EOP;          /* a stale flag would fail the next operation */
}

/** The old bytes out of the ART data cache: off, reset, on. */
static void dcacheFlush(void)
{
    const uint32_t acr = FLASH_ACR;
    if(acr & FLASH_ACR_DCEN)
    {
        FLASH_ACR = acr & ~FLASH_ACR_DCEN;
        FLASH_ACR = (acr & ~FLASH_ACR_DCEN) | FLASH_ACR_DCRST;
        FLASH_ACR = acr;
    }
}

bool hal_flashInit(void)
{
    _lastResult = 0;
    return true;
}

bool hal_flashRead(uint32_t addr, void *pBuf, size_t n)
{
    if(addr >= AREA_SIZE  ||  n > AREA_SIZE - addr)
        return false;
    memcpy(pBuf, (const void *)(HAL_FLASH_BASE + addr), n);
    _lastResult = 0;
    return true;
}

bool hal_flashWrite(uint32_t addr, const void *pData, size_t n)
{
    const uint8_t *src = pData;
    int result = 0;
    if(addr % HAL_FLASH_WRITE_ALIGN != 0  ||  n % HAL_FLASH_WRITE_ALIGN != 0
       ||  addr >= AREA_SIZE  ||  n > AREA_SIZE - addr)
        return false;
    while(n > 0  &&  result == 0)
    {
        uint32_t words = (uint32_t)(n / 4u), i;
        rtos_port_cs_t cs;
        if(words > CHUNK)
            words = CHUNK;
        cs = rtos_port_enterCritical();
        unlock();
        FLASH_CR = FLASH_CR_PSIZE_X32 | FLASH_CR_PG;
        for(i = 0; i < words  &&  result == 0; ++i)
        {
            uint32_t w;
            memcpy(&w, src, 4);                         /* the caller's buffer may be unaligned */
            *(volatile uint32_t *)(HAL_FLASH_BASE + addr) = w;
            result = waitDone(WORD_LIMIT_US);
            addr += 4u;
            src += 4;
            n -= 4u;
        }
        FLASH_CR = FLASH_CR_LOCK;
        dcacheFlush();
        rtos_port_exitCritical(cs);
    }
    _lastResult = result;
    return result == 0;
}

bool hal_flashEraseBlock(uint8_t block)
{
    rtos_port_cs_t cs;
    int result;
    if(block >= HAL_FLASH_BLOCKS)
        return false;
    cs = rtos_port_enterCritical();
    unlock();
    FLASH_CR = FLASH_CR_PSIZE_X32 | FLASH_CR_SER | FLASH_CR_SNB(HAL_FLASH_FIRST_SECTOR + block);
    FLASH_CR |= FLASH_CR_STRT;
    result = waitDone(ERASE_LIMIT_US);
    FLASH_CR = FLASH_CR_LOCK;
    dcacheFlush();
    rtos_port_exitCritical(cs);
    _lastResult = result;
    return result == 0;
}

#else
typedef int flash_stm32f4_unused_t;
#endif  /* PORT_SOC_STM32F4 */
