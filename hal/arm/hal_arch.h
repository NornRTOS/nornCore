#ifndef HAL_ARCH_INCLUDED
#define HAL_ARCH_INCLUDED
/**
 * @file hal_arch.h
 * Cortex-M specifics behind the generic HAL headers. Strings are ordinary flash
 * constants, so HAL_FSTR and PSTR are identity macros and HAL_PROGMEM is empty; delays
 * wait on the SoC's microsecond clock (soc_nowUs: TIMER0 on the RP2350, which runs from
 * the crystal whatever the CPU clock is; the dual timer on the MPS2).
 */

#include <stdint.h>
#include "port_regs.h"

#define HAL_FSTR(s)         (s)
#define HAL_PROGMEM
#ifndef PSTR
# define PSTR(s)            (s)
#endif

static inline char hal_flashReadByte(const char *p)
{
    return *p;
}

static inline uint32_t hal_ccount(void)
{
    return DWT_CYCCNT;
}

/** Busy wait. Interrupts stay enabled; the wait is at least \a us long. */
static inline void hal_delayUs(uint32_t us)
{
    const uint32_t start = soc_nowUs();
    while((uint32_t)(soc_nowUs() - start) <= us)
        ;
}

static inline void hal_delayMs(uint32_t ms)
{
    hal_delayUs(ms * 1000ul);
}

#endif  /* HAL_ARCH_INCLUDED */
