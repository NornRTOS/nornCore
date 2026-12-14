/**
 * @file flash.c
 * The hal/flash.h area on the RP2350: the last two 4 KB sectors of the QSPI flash
 * (HAL_FLASH_BASE, 0x3FE000 on the Pico 2 W's 4 MB part), through the ROM's flash
 * functions (datasheet 5.4.3): connect_internal_flash, flash_exit_xip, flash_range_erase,
 * flash_range_program, flash_flush_cache, flash_enter_cmd_xip. The flash cannot be read
 * through XIP while it is programmed, so the sequence runs from a function copied into
 * SRAM (.ramfunc, placed with .data) with every interrupt masked, calling nothing in
 * flash; an erase takes tens of milliseconds and the tick is caught up afterwards
 * (port/arm/soc_rp2350.c). The ROM's flash_enter_cmd_xip leaves XIP in the 03h serial read
 * mode at a quarter of the clock, fourteen times slower than the quad read the ROM set up
 * at boot (measured 2026-12-09: 1 MB in 50 ms at boot, 714 ms after a write), so the QMI
 * window registers (timing, read format, read command) are saved before the operation and
 * written back after it, and a few words of the image are read in both modes to prove the
 * fast one still answers; if not, the 03h mode stays.
 *
 * Every operation is inside the kernel's critical section, so
 * one task at a time is in here (the page buffer and the ROM sequence are shared), and
 * in an SMP build the other core is parked in SRAM with its interrupts off for the
 * duration (rtos_port_stallOtherCore): it may be running from flash. The code that must
 * be SRAM resident is flashOp and the port's stall spin, both .ramfunc, checked with
 * objdump (no branch into the XIP window, no literal in .rodata). Reads go through XIP.
 *
 * The QMI (datasheet 12.14): window 0's read path is M0_TIMING, M0_RFMT and M0_RCMD.
 *
 * The ROM programs whole 256 byte pages: a write fills a page buffer with 0xFF, which
 * leaves the other bytes of the page as they are (bits only go from 1 to 0), and
 * programs the page; a write across pages goes page by page.
 */

#include "flash.h"
#include "rtos.h"

#if defined(PORT_SOC_RP2350)

#define AREA_SIZE       ((uint32_t)HAL_FLASH_BLOCKS * HAL_FLASH_BLOCK_SIZE)
#define PAGE            256u
#define SECTOR_ERASE_CMD 0x20u
#define QMI_M0_TIMING   (*(volatile uint32_t *)0x400d000Cul)
#define QMI_M0_RFMT     (*(volatile uint32_t *)0x400d0010ul)
#define QMI_M0_RCMD     (*(volatile uint32_t *)0x400d0014ul)
#define XIP_PROBE_WORDS 4u              /* the vector table's first words, read in both modes */

typedef void (*romConnectFn_t)(void);
typedef void (*romExitXipFn_t)(void);
typedef void (*romEraseFn_t)(uint32_t addr, size_t count, uint32_t blockSize, uint8_t blockCmd);
typedef void (*romProgramFn_t)(uint32_t addr, const uint8_t *data, size_t count);
typedef void (*romFlushFn_t)(void);
typedef void (*romEnterXipFn_t)(void);

static struct
{
    romConnectFn_t connect;
    romExitXipFn_t exitXip;
    romEraseFn_t erase;
    romProgramFn_t program;
    romFlushFn_t flush;
    romEnterXipFn_t enterXip;
} _rom;
static int _lastResult;
static uint8_t _page[PAGE] __attribute__((aligned(4)));
static bool _xipSlow;                   /* the fast read mode could not be restored (diagnostics) */

int hal_flashLastResult(void) { return _lastResult; }
bool hal_flashXipSlow(void) { return _xipSlow; }

/** Around every operation: the critical section (one caller at a time, nothing preempts
    the page buffer), and the other core parked while the flash is unreadable. */
static rtos_port_cs_t begin(void)
{
    const rtos_port_cs_t cs = rtos_port_enterCritical();
#if RTOS_CFG_SMP
    rtos_port_stallOtherCore();         /* it may run from flash */
#endif
    return cs;
}

static void end(rtos_port_cs_t cs)
{
#if RTOS_CFG_SMP
    rtos_port_resumeOtherCore();
#endif
    rtos_port_exitCritical(cs);
}

static uintptr_t romLookup(uint32_t code)
{
    typedef uintptr_t (*lookupFn_t)(uint32_t code, uint32_t mask);
    uintptr_t addr = SOC_ROM_BASE + 0x16;
    lookupFn_t lookup;
    __asm__ __volatile__ ("" : "+r"(addr));
    lookup = (lookupFn_t)(uintptr_t)*(const volatile uint16_t *)addr;
    return lookup(code, ROM_FLAG_FUNC_ARM_SEC);
}

/** The whole sequence out of XIP and back, from SRAM, interrupts off: \a erase sectors
    (count bytes) or program \a count bytes of \a data (pages) at the absolute flash
    offset \a addr. Nothing here may touch the flash: no calls but the ROM's, no constants
    in .rodata (the ROM pointers and the page buffer are in SRAM). */
static void __attribute__((section(".ramfunc"), noinline))
flashOp(uint32_t addr, const uint8_t *data, size_t count, bool erase)
{
    const volatile uint32_t * const image = (const volatile uint32_t *)SOC_XIP_BASE;
    uint32_t primask, timing, rfmt, rcmd, slowTiming, slowRfmt, slowRcmd, sample[XIP_PROBE_WORDS], i;
    bool same = true;
    __asm__ __volatile__ ("mrs %0, primask\n\tcpsid i\n\tdsb\n\tisb" : "=r"(primask) : : "memory");
    timing = QMI_M0_TIMING; rfmt = QMI_M0_RFMT; rcmd = QMI_M0_RCMD;     /* the mode the ROM chose at boot */
    _rom.connect();
    _rom.exitXip();
    if(erase)
        _rom.erase(addr, count, HAL_FLASH_BLOCK_SIZE, SECTOR_ERASE_CMD);
    else
        _rom.program(addr, data, count);
    _rom.flush();
    _rom.enterXip();                    /* 03h serial read: slow, right on any part */
    slowTiming = QMI_M0_TIMING; slowRfmt = QMI_M0_RFMT; slowRcmd = QMI_M0_RCMD;
    for(i = 0; i < XIP_PROBE_WORDS; ++i)
        sample[i] = image[i];
    /* Back to the boot mode, and the same words again through a flushed cache: a part
       that does not answer the fast read (its quad enable gone) gives other words, and
       then the slow mode stays. */
    QMI_M0_TIMING = timing; QMI_M0_RFMT = rfmt; QMI_M0_RCMD = rcmd;
    _rom.flush();
    for(i = 0; i < XIP_PROBE_WORDS; ++i)
        if(image[i] != sample[i])
            same = false;
    if(!same)
    {
        QMI_M0_TIMING = slowTiming; QMI_M0_RFMT = slowRfmt; QMI_M0_RCMD = slowRcmd;
        _rom.flush();
        _xipSlow = true;
    }
    __asm__ __volatile__ ("dsb\n\tisb\n\tmsr primask, %0" : : "r"(primask) : "memory");
}

bool hal_flashInit(void)
{
    _rom.connect  = (romConnectFn_t)romLookup('I' | ('F' << 8));
    _rom.exitXip  = (romExitXipFn_t)romLookup('E' | ('X' << 8));
    _rom.erase    = (romEraseFn_t)romLookup('R' | ('E' << 8));
    _rom.program  = (romProgramFn_t)romLookup('R' | ('P' << 8));
    _rom.flush    = (romFlushFn_t)romLookup('F' | ('C' << 8));
    _rom.enterXip = (romEnterXipFn_t)romLookup('C' | ('X' << 8));
    _lastResult = (_rom.connect  &&  _rom.exitXip  &&  _rom.erase  &&  _rom.program  &&  _rom.flush  &&  _rom.enterXip) ? 0 : 1;
    return _lastResult == 0;
}

bool hal_flashRead(uint32_t addr, void *pBuf, size_t n)
{
    /* Through the untranslated window: with a partition table the ROM maps only the booted
       partition at SOC_XIP_BASE, and the area lies outside it (hal/arm/ota.c). */
    const volatile uint8_t *src = (const volatile uint8_t *)(SOC_XIP_NOTRANSLATE_BASE + HAL_FLASH_BASE + addr);
    uint8_t *dst = pBuf;
    if(addr >= AREA_SIZE  ||  n > AREA_SIZE - addr)
        return false;
    while(n-- > 0)
        *dst++ = *src++;
    _lastResult = 0;
    return true;
}

bool hal_flashWrite(uint32_t addr, const void *pData, size_t n)
{
    const uint8_t *src = pData;
    if(addr % HAL_FLASH_WRITE_ALIGN != 0  ||  n % HAL_FLASH_WRITE_ALIGN != 0
       ||  addr >= AREA_SIZE  ||  n > AREA_SIZE - addr  ||  _rom.program == NULL)
        return false;
    while(n > 0)
    {
        const uint32_t pageBase = addr & ~(PAGE - 1u);
        const uint32_t offset = addr - pageBase;
        size_t take = PAGE - offset, i;
        rtos_port_cs_t cs;
        if(take > n)
            take = n;
        cs = begin();                   /* one page per section: the tick is lost for a page's program time only */
        for(i = 0; i < PAGE; ++i)
            _page[i] = 0xFFu;
        for(i = 0; i < take; ++i)
            _page[offset + i] = src[i];
        flashOp(HAL_FLASH_BASE + pageBase, _page, PAGE, false);
        end(cs);
        addr += (uint32_t)take;
        src += take;
        n -= take;
    }
    _lastResult = 0;
    return true;
}

/* ---- hal/arm/flash_arm.h: the chip's flash for hal/arm/ota.c ---------------------------- */

bool flashArm_ready(void)
{
    return _rom.program != NULL;
}

void flashArm_eraseSector(uint32_t storage)
{
    const rtos_port_cs_t cs = begin();
    flashOp(storage & ~(HAL_FLASH_BLOCK_SIZE - 1u), NULL, HAL_FLASH_BLOCK_SIZE, true);
    end(cs);
}

void flashArm_programPage(uint32_t storage, const uint8_t *data)
{
    rtos_port_cs_t cs;
    size_t i;
    cs = begin();
    for(i = 0; i < PAGE; ++i)
        _page[i] = data[i];                 /* from SRAM, whatever the caller's buffer is */
    flashOp(storage & ~(PAGE - 1u), _page, PAGE, false);
    end(cs);
}

bool hal_flashEraseBlock(uint8_t block)
{
    rtos_port_cs_t cs;
    if(block >= HAL_FLASH_BLOCKS  ||  _rom.erase == NULL)
        return false;
    cs = begin();
    flashOp(HAL_FLASH_BASE + (uint32_t)block * HAL_FLASH_BLOCK_SIZE, NULL, HAL_FLASH_BLOCK_SIZE, true);
    end(cs);
    _lastResult = 0;
    return true;
}

#else
typedef int flash_arm_unused_t;
#endif  /* PORT_SOC_RP2350 */
