/**
 * @file uart.c
 * Driver for UART0 of the RP2350 (a PL011) on GP0 (TX) and GP1 (RX): polled transmit,
 * polled or interrupt driven receive (a callback per byte, or a stream buffer with
 * UART_CFG_RX_STREAM). Clocked from clk_peri, which follows the CPU clock (F_CPU).
 */

#include "uart.h"
#include "rtos.h"

#if defined(PORT_SOC_RP2350)  &&  !UART_CFG_USB_CDC

#define UART            SOC_UART0_BASE
#define PIN_TX          0u
#define PIN_RX          1u

static uint32_t _baud = 0;

uint32_t uart_currentBaud(void)
{
    return _baud != 0 ? _baud : UART_BAUD_DEFAULT;
}

void uart_init(uint32_t baud)
{
    /* Divisor in 1/64 steps of clk / (16 * baud): the integer part in IBRD, the fraction
       in FBRD, latched by the write to LCR_H that follows them. */
    uint32_t div64, ibrd, fbrd;

    if(baud == 0u)
        baud = UART_BAUD_DEFAULT;
    if(_baud != 0)
        uart_flush();
    _baud = baud;

    PADS_BANK0_GPIO(PIN_TX) = PADS_DRIVE_4MA | PADS_SCHMITT;
    PADS_BANK0_GPIO(PIN_RX) = PADS_IE | PADS_SCHMITT | PADS_PUE;
    IO_BANK0_GPIO_CTRL(PIN_TX) = IO_FUNCSEL_UART;
    IO_BANK0_GPIO_CTRL(PIN_RX) = IO_FUNCSEL_UART;

    div64 = (8ul * (uint32_t)F_CPU / baud + 1ul) / 2ul;        /* 64 * clk / (16 * baud), rounded */
    ibrd = div64 >> 6;
    fbrd = div64 & 0x3Fu;
    if(ibrd == 0) { ibrd = 1; fbrd = 0; }
    if(ibrd >= 65535) { ibrd = 65535; fbrd = 0; }

    UART_CR(UART) = 0;
    UART_IBRD(UART) = ibrd;
    UART_FBRD(UART) = fbrd;
    UART_LCR_H(UART) = UART_LCR_H_WLEN8 | UART_LCR_H_FEN;
    UART_CR(UART) = UART_CR_UARTEN | UART_CR_TXE | UART_CR_RXE;
}

void uart_putc(char c)
{
    while(UART_FR(UART) & UART_FR_TXFF)
        ;
    UART_DR(UART) = (uint8_t)c;
}

int16_t uart_getc(void)
{
    if(UART_FR(UART) & UART_FR_RXFE)
        return -1;
    return (int16_t)(UART_DR(UART) & 0xFFu);
}

static void (*_rxFn)(uint8_t c, void *arg);
static void *_rxArg;

static void rxIsr(void)
{
    while((UART_FR(UART) & UART_FR_RXFE) == 0)
    {
        const uint8_t c = (uint8_t)(UART_DR(UART) & 0xFFu);
        if(_rxFn != NULL)
            _rxFn(c, _rxArg);
    }
    UART_ICR(UART) = UART_INT_RX | UART_INT_RT;
}

void uart_onReceive(void (*fn)(uint8_t c, void *arg), void *arg)
{
    /* Callback and argument change together: a receive interrupt between the two stores
       would call the old function with the new argument (or NULL). */
    const rtos_port_cs_t cs = rtos_port_enterCritical();
    _rxArg = arg;
    _rxFn = fn;
    if(fn != NULL)
    {
        UART_IFLS(UART) = 0;                        /* receive interrupt at 1/8 of the FIFO (4 bytes), plus the timeout */
        UART_ICR(UART) = UART_INT_RX | UART_INT_RT;
        UART_IMSC(UART) = UART_INT_RX | UART_INT_RT;
        rtos_port_attachInterrupt(IRQ_UART0, rxIsr);
    }
    else
        UART_IMSC(UART) = 0;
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

/** Wait until every queued byte has left the shifter, e.g. before changing the baud rate. */
void uart_flush(void)
{
    while(UART_FR(UART) & UART_FR_BUSY)
        ;
}

#else
typedef int uart_arm_unused_t;
#endif  /* PORT_SOC_RP2350 && !UART_CFG_USB_CDC */
