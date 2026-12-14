/**
 * @file uart_stm32f4.c
 * Driver for USART1 of the STM32F4 (RM0368 19) on PA9 (TX) and PA10 (RX), alternate
 * function 7: polled transmit, polled or interrupt driven receive (a callback per byte, or
 * a stream buffer with UART_CFG_RX_STREAM). Clocked from APB2 (84 MHz on the Black Pill
 * F401). The console of BOARD=blackpill_f401 until the USB CDC port takes over, and with
 * F401_CONSOLE=usart1 through an adapter afterwards.
 */

#include "uart.h"
#include "rtos.h"
#include "gpio.h"

#if defined(PORT_SOC_STM32F4)  &&  !UART_CFG_USB_CDC

#define UART            SOC_USART1_BASE
#define PIN_TX          (GPIO_PORT_A * 16u + 9u)
#define PIN_RX          (GPIO_PORT_A * 16u + 10u)
#define AF_USART1       7u

static uint32_t _baud = 0;
static void (*_rxFn)(uint8_t c, void *arg);
static void *_rxArg;

uint32_t uart_currentBaud(void)
{
    return _baud != 0 ? _baud : UART_BAUD_DEFAULT;
}

void uart_init(uint32_t baud)
{
    if(baud == 0u)
        baud = UART_BAUD_DEFAULT;
    if(_baud != 0)
        uart_flush();
    _baud = baud;

    RCC_APB2ENR |= RCC_APB2_USART1;
    (void)RCC_APB2ENR;
    gpio_stm32Alternate(PIN_TX, AF_USART1, 0u);
    gpio_stm32Alternate(PIN_RX, AF_USART1, 1u);         /* pulled up: an open line reads idle */

    /* Oversampling by 16: BRR is the clock over the baud rate, mantissa and the 4 bit
       fraction in one (RM0368 19.3.4), rounded. */
    USART_CR1(UART) = 0;
    USART_BRR(UART) = (SOC_APB2_HZ + baud / 2u) / baud;
    USART_CR2(UART) = 0;
    USART_CR3(UART) = 0;
    /* A receive callback registered before a change of rate keeps its interrupt. */
    USART_CR1(UART) = USART_CR1_UE | USART_CR1_TE | USART_CR1_RE
                      | (_rxFn != NULL ? USART_CR1_RXNEIE : 0u);
}

void uart_putc(char c)
{
    while((USART_SR(UART) & USART_SR_TXE) == 0)
        ;
    USART_DR(UART) = (uint8_t)c;
}

int16_t uart_getc(void)
{
    const uint32_t sr = USART_SR(UART);
    if((sr & (USART_SR_RXNE | USART_SR_ORE)) == 0)
        return -1;
    return (int16_t)(USART_DR(UART) & 0xFFu);           /* the read clears RXNE and ORE */
}

static void rxIsr(void)
{
    while(USART_SR(UART) & (USART_SR_RXNE | USART_SR_ORE))
    {
        const uint8_t c = (uint8_t)(USART_DR(UART) & 0xFFu);
        if(_rxFn != NULL)
            _rxFn(c, _rxArg);
    }
}

void uart_onReceive(void (*fn)(uint8_t c, void *arg), void *arg)
{
    /* Callback and argument change together (see the RP2350 driver). */
    const rtos_port_cs_t cs = rtos_port_enterCritical();
    _rxArg = arg;
    _rxFn = fn;
    if(fn != NULL)
    {
        rtos_port_attachInterrupt(IRQ_USART1, rxIsr);
        USART_CR1(UART) |= USART_CR1_RXNEIE;
    }
    else
        USART_CR1(UART) &= ~USART_CR1_RXNEIE;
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

/** Wait until every queued byte has left the shifter. */
void uart_flush(void)
{
    if(_baud == 0)
        return;
    while((USART_SR(UART) & USART_SR_TC) == 0)
        ;
}

#else
typedef int uart_stm32f4_unused_t;
#endif  /* PORT_SOC_STM32F4 && !UART_CFG_USB_CDC */
