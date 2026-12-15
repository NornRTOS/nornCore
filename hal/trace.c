/**
 * @file trace.c
 * Ring buffer recorder for the kernel trace hook, and its dump (the NTRACE format of
 * trace.h).
 */

#include "trace.h"
#include "uart.h"

static trace_entry_t _buf[TRACE_DEPTH];
static uint32_t _count = 0;
static volatile uint8_t _dumping = 0;      /* the buffer is being printed: not written */

void trace_record(uint8_t event, uint32_t a, uint32_t b)
{
    trace_entry_t *e;

    if(_dumping)
        return;
    e = &_buf[_count % TRACE_DEPTH];
    e->time = (uint32_t)rtos_port_getRunTimeCounter();
    e->event = event;
    e->a = a;
    e->b = b;
#if RTOS_CFG_SMP
    e->core = rtos_port_coreId();
#else
    e->core = 0;
#endif
    ++ _count;
}

uint32_t trace_count(void)
{
    return _count;
}

void trace_dump(void)
{
    uint32_t n, first, now, sum = 0, i;
    rtos_cs_t cs;

    /* The count and the time where the dump begins, read together; from here on the
       buffer stands still until the last line is out. */
    cs = rtos_enterCritical();
    _dumping = 1;
    n = _count < TRACE_DEPTH ? _count : TRACE_DEPTH;
    first = _count - n;
    now = (uint32_t)rtos_port_getRunTimeCounter();
    rtos_exitCritical(cs);

    uart_puts("\r\nNTRACE 1 hz=");
    uart_putU32((uint32_t)RTOS_RUNTIME_HZ);
    uart_puts(" now=");
    uart_putU32(now);
    uart_puts(" events=");
    uart_putU32(first + n);
    uart_puts(" kept=");
    uart_putU32(n);
    uart_puts(" cores=");
#if RTOS_CFG_SMP
    uart_putU32(RTOS_PORT_CORES);
#else
    uart_putU32(1);
#endif
    uart_puts("\r\n");

    for(i = 0; i < n; ++i)
    {
        const trace_entry_t * const e = &_buf[(first + i) % TRACE_DEPTH];
        uart_puts("T ");
        uart_putU32(e->time);
        uart_putc(' ');
        uart_putU32(e->event);
        uart_putc(' ');
        uart_putU32(e->a);
        uart_putc(' ');
        uart_putU32(e->b);
        uart_putc(' ');
        uart_putU32(e->core);
        uart_puts("\r\n");
        sum += e->time + e->event + e->a + e->b + e->core;
    }

    uart_puts("NTRACE END ");
    uart_putU32(n);
    uart_putc(' ');
    uart_putU32(sum);
    uart_puts("\r\n");
    _dumping = 0;
}
