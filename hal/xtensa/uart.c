/**
 * @file uart.c
 * Driver for UART0 of the ESP32 and the ESP32-S3: polled transmit, polled or interrupt driven receive (a
 * callback per byte, or a stream buffer with UART_CFG_RX_STREAM). The ROM has already
 * configured the pins and the UART (8N1, 115200 from the crystal), so uart_init only sets
 * the divider. The UART is
 * clocked from the APB clock, which equals the crystal until a PLL is configured.
 */

#include "uart.h"
#include "rtos.h"

#define UART_FIFO       PORT_REG(DR_REG_UART_BASE + 0x00)
#define UART_INT_ST     PORT_REG(DR_REG_UART_BASE + 0x08)
#define UART_INT_ENA    PORT_REG(DR_REG_UART_BASE + 0x0C)
#define UART_INT_CLR    PORT_REG(DR_REG_UART_BASE + 0x10)
#define UART_CLKDIV     PORT_REG(DR_REG_UART_BASE + 0x14)
#define UART_STATUS     PORT_REG(DR_REG_UART_BASE + 0x1C)
#define UART_CONF0      PORT_REG(DR_REG_UART_BASE + 0x20)
#define UART_CONF1      PORT_REG(DR_REG_UART_BASE + 0x24)
/* The receive FIFO: on the ESP32 through the AHB mirror of the UART (reads through the
   DPORT address can return stale bytes at high rates, ESP-IDF does the same), on the S3
   the register itself (soc_*.h). */
#define UART_FIFO_RX    PORT_REG(SOC_UART_RX_FIFO_ADDR)
#define UART_MEM_CONF   PORT_REG(DR_REG_UART_BASE + 0x60)
#define UART_CLK_CONF   PORT_REG(DR_REG_UART_BASE + 0x78)

#define UART_INT_RXFIFO_FULL    (1ul << 0)
#define UART_INT_RXFIFO_TOUT    (1ul << 8)
#define UART_RX_FULL_THRESHOLD  32ul    /* bytes in the FIFO before an interrupt */
#define UART_RX_TIMEOUT         2ul     /* byte times of silence before an interrupt */
#define SRC_UART0               SOC_SRC_UART0
#define CPU_INT_UART0           18u     /* a free level 1 interrupt */

#define UART_TXFIFO_CNT(status)   (((status) >> 16) & SOC_UART_FIFO_CNT_MASK)
#define UART_RXFIFO_CNT(status)   ((status) & SOC_UART_FIFO_CNT_MASK)
#define UART_TICK_REF_ALWAYS_ON   (1ul << 27)
#define UART_FIFO_DEPTH           SOC_UART_FIFO_DEPTH

#ifndef HAL_APB_HZ
# define HAL_APB_HZ     F_CPU
#endif

static uint32_t _baud = 0;

uint32_t uart_currentBaud(void)
{
    return _baud != 0 ? _baud : UART_BAUD_DEFAULT;
}

void uart_init(uint32_t baud)
{
    if(baud == 0u)
        baud = UART_BAUD_DEFAULT;

#if defined(PORT_SOC_ESP32S3)
    /* The S3's UART has a clock of its own (UART_CLK_CONF): the crystal, divider 1
       (SCLK_SEL 3 in bits 20..21, SCLK_DIV_NUM 0 in 12..19, no fraction in 0..11, the
       clock enables 22, 24 and 25), so that the baud rate stands whatever the CPU runs
       at. The divider itself is in 1/16 steps as on the ESP32, 12 integer bits. */
    const uint32_t div16 = (SOC_UART_SCLK_HZ * 16ul + baud / 2ul) / baud;

    _baud = baud;
    uart_flush();
    UART_CLK_CONF = (UART_CLK_CONF & ~((3ul << 20) | (0xFFul << 12) | 0xFFFul))
                    | (3ul << 20) | (1ul << 22) | (1ul << 24) | (1ul << 25);
    UART_CLKDIV = (div16 >> 4) | ((div16 & 0x0Fu) << 20);
#else
    /* Divider in 1/16 steps: integer part bits 0..19, fraction bits 20..23. The ROM left
       8N1 at roughly 115200 (divider 341.5) and its last log line may still be in the
       FIFO, so let that drain before the divider changes. */
    const uint32_t div16 = (HAL_APB_HZ * 16ul + baud / 2ul) / baud;

    _baud = baud;
    uart_flush();
    UART_CONF0 |= UART_TICK_REF_ALWAYS_ON;
    UART_CLKDIV = (div16 >> 4) | ((div16 & 0x0Fu) << 20);
#endif
}

void uart_putc(char c)
{
    while(UART_TXFIFO_CNT(UART_STATUS) >= UART_FIFO_DEPTH - 1u)
        ;
    UART_FIFO = (uint8_t)c;
}

int16_t uart_getc(void)
{
    if(UART_RXFIFO_CNT(UART_STATUS) != 0)
        return (int16_t)(UART_FIFO & 0xFFu);
    return -1;
}

static void (*_rxFn)(uint8_t c, void *arg);
static void *_rxArg;

static void rxIsr(void)
{
    const uint32_t st = UART_INT_ST;
    while(UART_RXFIFO_CNT(UART_STATUS) != 0)
    {
        const uint8_t c = (uint8_t)(UART_FIFO_RX & 0xFFu);
        if(_rxFn != NULL)
            _rxFn(c, _rxArg);
    }
    UART_INT_CLR = st;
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
#if defined(PORT_SOC_ESP32S3)
        /* Full threshold in CONF1 bits 0..9, the timeout enable is CONF1 bit 23 and its
           threshold MEM_CONF bits 17..26. */
        UART_CONF1 = (UART_CONF1 & ~0x3FFul) | UART_RX_FULL_THRESHOLD | (1ul << 23);
        UART_MEM_CONF = (UART_MEM_CONF & ~(0x3FFul << 17)) | (UART_RX_TIMEOUT << 17);
#else
        UART_CONF1 = (UART_CONF1 & ~(0x7Ful | (0x7Ful << 24)))
                     | UART_RX_FULL_THRESHOLD | (UART_RX_TIMEOUT << 24) | (1ul << 31);
#endif
        UART_INT_CLR = UART_INT_RXFIFO_FULL | UART_INT_RXFIFO_TOUT;
        UART_INT_ENA |= UART_INT_RXFIFO_FULL | UART_INT_RXFIFO_TOUT;
        rtos_port_attachInterrupt(CPU_INT_UART0, SRC_UART0, rxIsr);
    }
    else
        UART_INT_ENA &= ~(UART_INT_RXFIFO_FULL | UART_INT_RXFIFO_TOUT);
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

/** Wait until every queued byte has left the FIFO, e.g. before changing the baud rate. */
void uart_flush(void)
{
    while(UART_TXFIFO_CNT(UART_STATUS) != 0)
        ;
}
