/**
 * @file uart_cmsdk.c
 * Driver for the CMSDK UART0 of the MPS2 AN505 (QEMU): polled transmit, polled or
 * interrupt driven receive (a callback per byte, or a stream buffer with
 * UART_CFG_RX_STREAM). The baud divider is SYSCLK / baud; the model ignores timing.
 */

#include "uart.h"
#include "rtos.h"

#if defined(PORT_SOC_MPS2)

#define UART            SOC_UART0_BASE

static uint32_t _baud = 0;

uint32_t uart_currentBaud(void)
{
    return _baud != 0 ? _baud : UART_BAUD_DEFAULT;
}

static void (*_rxFn)(uint8_t c, void *arg);
static void *_rxArg;

void uart_init(uint32_t baud)
{
    if(baud == 0u)
        baud = UART_BAUD_DEFAULT;
    _baud = baud;
    CMSDK_UART_BAUDDIV(UART) = SOC_SYSCLK_HZ / baud;
    /* A receive callback registered before a change of rate keeps its interrupt. */
    CMSDK_UART_CTRL(UART) = CMSDK_UART_CTRL_TX_EN | CMSDK_UART_CTRL_RX_EN
                            | (_rxFn != NULL ? CMSDK_UART_CTRL_RX_INTEN : 0u);
}

void uart_putc(char c)
{
    while(CMSDK_UART_STATE(UART) & CMSDK_UART_STATE_TXFULL)
        ;
    CMSDK_UART_DATA(UART) = (uint8_t)c;
}

int16_t uart_getc(void)
{
    if((CMSDK_UART_STATE(UART) & CMSDK_UART_STATE_RXFULL) == 0)
        return -1;
    return (int16_t)(CMSDK_UART_DATA(UART) & 0xFFu);
}

static void rxIsr(void)
{
    while(CMSDK_UART_STATE(UART) & CMSDK_UART_STATE_RXFULL)
    {
        const uint8_t c = (uint8_t)(CMSDK_UART_DATA(UART) & 0xFFu);
        if(_rxFn != NULL)
            _rxFn(c, _rxArg);
    }
    CMSDK_UART_INTSTATUS(UART) = CMSDK_UART_INT_RX;
}

void uart_onReceive(void (*fn)(uint8_t c, void *arg), void *arg)
{
    const rtos_port_cs_t cs = rtos_port_enterCritical();
    _rxArg = arg;
    _rxFn = fn;
    if(fn != NULL)
    {
        CMSDK_UART_INTSTATUS(UART) = CMSDK_UART_INT_RX;
        CMSDK_UART_CTRL(UART) |= CMSDK_UART_CTRL_RX_INTEN;
        rtos_port_attachInterrupt(IRQ_UART0_RX, rxIsr);
    }
    else
        CMSDK_UART_CTRL(UART) &= ~CMSDK_UART_CTRL_RX_INTEN;
    rtos_port_exitCritical(cs);
}

#if UART_CFG_RX_STREAM
static void streamByte(uint8_t c, void *arg)
{
    (void)rtos_streamWriteFromIsr(arg, &c, 1);
}

void uart_setRxStream(struct rtos_stream *pS)
{
    uart_onReceive(pS != NULL ? streamByte : NULL, pS);
}
#endif

void uart_flush(void)
{
    while(CMSDK_UART_STATE(UART) & CMSDK_UART_STATE_TXFULL)
        ;
}

#else
typedef int uart_cmsdk_unused_t;
#endif  /* PORT_SOC_MPS2 */
