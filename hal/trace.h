#ifndef TRACE_INCLUDED
#define TRACE_INCLUDED
/**
 * @file trace.h
 * Ring buffer recorder for the kernel trace hook (RTOS_CFG_TRACE). The application
 * implements rtos_traceHook by calling trace_record:
 *
 *     void rtos_traceHook(uint8_t event, uint32_t a, uint32_t b) { trace_record(event, a, b); }
 *
 * and prints the buffer with trace_dump when it wants to look: from a console command,
 * after a test, or from rtos_panicHook when something went wrong. TRACE_DEPTH entries are
 * kept (16 bytes each); the oldest are overwritten.
 *
 * The dump is text, one line per event, made to be read by a program (nornForge turns
 * it into a timeline for Trace Compass) and still by a person:
 *
 *     NTRACE 1 hz=240000000 now=1834201764 events=1532 kept=64 cores=1
 *     T 1833112211 1 2 1 0
 *     T 1833118030 2 1 3 0
 *     ...
 *     NTRACE END 64 3021447715
 *
 *   NTRACE 1   the format and its version.
 *   hz         the time stamps' clock, RTOS_RUNTIME_HZ (the run time counter).
 *   now        the counter when the dump began, the low 32 bits.
 *   events     events recorded since the start; events - kept were overwritten.
 *   kept       the T lines that follow, oldest first.
 *   cores      1, or the cores of an SMP kernel.
 *   T          time (the low 32 bits of the counter), event (RTOS_TRACE_*), a, b (as
 *              rtos.h's trace events define them), the core the event happened on.
 *   END        the T lines' count again and the sum (modulo 2^32) of every number on
 *              them, so that a reader knows the dump arrived whole.
 *
 * Time stamps are 32 bits: a reader takes each one as later than the one before, which
 * holds while events are less than 2^32 counts apart (at 240 MHz 17.8 s, at the AVR's
 * 250 kHz 4.7 hours). Recording pauses while the dump runs, so that the buffer does not
 * change under it; the events of that time are not recorded.
 */

#include <stdint.h>
#include "rtos.h"

#ifndef TRACE_DEPTH
# define TRACE_DEPTH    32u
#endif

typedef struct trace_entry
{
    uint32_t time;                  /**< the run time counter, low 32 bits */
    uint32_t a;
    uint32_t b;
    uint8_t event;                  /**< RTOS_TRACE_* */
    uint8_t core;                   /**< the core it happened on; 0 without SMP */
} trace_entry_t;

/** Store one entry. Interrupts must be disabled (true inside rtos_traceHook). */
void trace_record(uint8_t event, uint32_t a, uint32_t b);

/** Print the buffer on the console UART in the NTRACE format above, oldest first. */
void trace_dump(void);

/** Number of entries recorded so far (may exceed TRACE_DEPTH). */
uint32_t trace_count(void);

#endif  /* TRACE_INCLUDED */
