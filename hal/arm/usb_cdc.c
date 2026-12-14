/**
 * @file usb_cdc.c
 * The console as a USB serial port (CDC-ACM) on the chip's own USB device controller:
 * neither the Pico 2 W nor the Black Pill F401 has a USB-UART bridge, so this is what a
 * host sees on the cable. The
 * hal/uart.h API over it, chosen with UART_CFG_USB_CDC 1 (hal/arm/uart.c, the UART0
 * driver, is then out of the image). No USB stack: enumeration, one configuration with
 * the two CDC interfaces (control with its interrupt endpoint, data with a bulk pair),
 * the four class requests a terminal uses, and the buffers, in this file; the controller
 * itself in a header of its own included below (usb_hw_rp2350.h: the RP2350's; usb_hw_dwc2.h:
 * Synopsys' DWC2 OTG core of the STM32F4), behind the static interface "The controller"
 * lists, so that both compile into one unit as before.
 *
 * Layout: endpoint 0 for control, endpoint 1 IN for the CDC notifications (never sent),
 * endpoint 2 OUT and IN for the data, 64 byte packets. Received bytes go to the callback
 * (uart_onReceive, the stream with UART_CFG_RX_STREAM) or to a ring uart_getc reads.
 * Written bytes go to a ring the IN endpoint drains a packet at a time, so that what an
 * application writes before the host opens the port (the banner, the first log lines) is
 * delivered when it does; a full ring drops the byte when no host is listening, and
 * waits up to UART_CFG_USB_TX_WAIT_MS when one is. The ring survives a reset (.noinit),
 * so the last lines before a panic or a watchdog reset come out after the restart.
 *
 * Everything is driven by cdc_service(): from the controller's interrupt at the kernel
 * level once the kernel runs, and from uart_putc/uart_getc under a critical section when
 * it does not (an application without the scheduler, the first lines before rtos_start):
 * the port works with interrupts masked, as a polled UART does.
 *
 * Identity: UART_CFG_USB_VID/PID default to pid.codes' test pair 0x1209/0x0001, which may
 * not ship in a product; a product sets its own. The host's baud rate changes nothing
 * on the link; 1200 restarts the board into its ROM loader (rtos_port_resetToBootloader:
 * BOOTSEL on the RP2350, DFU on the STM32F4), so `make upload` needs no button.
 */

#include "uart.h"
#include "rtos.h"

#if (defined(PORT_SOC_RP2350) || defined(PORT_SOC_STM32F4))  &&  UART_CFG_USB_CDC

#ifndef UART_CFG_USB_VID
# define UART_CFG_USB_VID       0x1209u
#endif
#ifndef UART_CFG_USB_PID
# define UART_CFG_USB_PID       0x0001u
#endif
#ifndef UART_CFG_USB_TX_RING
# define UART_CFG_USB_TX_RING   1024u
#endif
#ifndef UART_CFG_USB_RX_RING
# define UART_CFG_USB_RX_RING   256u
#endif
#ifndef UART_CFG_USB_TX_WAIT_MS
# define UART_CFG_USB_TX_WAIT_MS 200u
#endif
#ifndef UART_CFG_USB_TRACE
# define UART_CFG_USB_TRACE     0
#endif
/* Nothing leaves the ring before the host has opened the port (DTR), and the backlog
   waits this long after DTR: a host opens the port, asserts DTR and then flushes its
   input (pyserial does), so bytes sent in those first milliseconds are thrown away. */
#ifndef UART_CFG_USB_DTR_GRACE_US
# define UART_CFG_USB_DTR_GRACE_US 250000ul
#endif

#define EP_NOTIFY       1u
#define EP_DATA         2u
#define PACKET          64u

/* Standard requests and descriptor types (USB 2.0, chapter 9); CDC (PSTN 1.2, 6.3). */
#define REQ_GET_STATUS          0x00
#define REQ_CLEAR_FEATURE       0x01
#define REQ_SET_FEATURE         0x03
#define REQ_SET_ADDRESS         0x05
#define REQ_GET_DESCRIPTOR      0x06
#define REQ_GET_CONFIGURATION   0x08
#define REQ_SET_CONFIGURATION   0x09
#define REQ_GET_INTERFACE       0x0A
#define REQ_SET_INTERFACE       0x0B
#define CDC_SET_LINE_CODING     0x20
#define CDC_GET_LINE_CODING     0x21
#define CDC_SET_CONTROL_LINE_STATE 0x22
#define DT_DEVICE               1
#define DT_CONFIGURATION        2
#define DT_STRING               3
#define REQ_TYPE_MASK           0x60
#define REQ_TYPE_STANDARD       0x00
#define REQ_TYPE_CLASS          0x20
#define REQ_DIR_IN              0x80

/*
 * Descriptors
 */

#define LO(x)   ((uint8_t)((x) & 0xFFu))
#define HI(x)   ((uint8_t)(((x) >> 8) & 0xFFu))

static const uint8_t _deviceDesc[18] =
{
    18, DT_DEVICE, 0x00, 0x02,          /* USB 2.0 */
    0x02, 0x00, 0x00,                   /* class CDC, the interfaces say the rest */
    PACKET,                             /* endpoint 0 packet size */
    LO(UART_CFG_USB_VID), HI(UART_CFG_USB_VID), LO(UART_CFG_USB_PID), HI(UART_CFG_USB_PID),
    0x00, 0x01,                         /* device version 1.0 */
    1, 2, 3,                            /* strings: manufacturer, product, serial */
    1                                   /* one configuration */
};

#define CONFIG_TOTAL    (9 + 9 + 5 + 5 + 4 + 5 + 7 + 9 + 7 + 7)
static const uint8_t _configDesc[CONFIG_TOTAL] =
{
    9, DT_CONFIGURATION, LO(CONFIG_TOTAL), HI(CONFIG_TOTAL), 2, 1, 0, 0x80, 125,  /* bus powered, 250 mA */
    /* interface 0: CDC communication, abstract control model */
    9, 4, 0, 0, 1, 0x02, 0x02, 0x00, 0,
    5, 0x24, 0x00, 0x10, 0x01,          /* header, CDC 1.10 */
    5, 0x24, 0x01, 0x00, 1,             /* call management: none, data interface 1 */
    4, 0x24, 0x02, 0x02,                /* ACM: line coding and control line state */
    5, 0x24, 0x06, 0, 1,                /* union: control 0, data 1 */
    7, 5, 0x80 | EP_NOTIFY, 0x03, 8, 0, 16,     /* interrupt IN, 8 bytes, 16 ms */
    /* interface 1: CDC data */
    9, 4, 1, 0, 2, 0x0A, 0x00, 0x00, 0,
    7, 5, EP_DATA, 0x02, PACKET, 0, 0,          /* bulk OUT */
    7, 5, 0x80 | EP_DATA, 0x02, PACKET, 0, 0,   /* bulk IN */
};

static const uint8_t _langDesc[4] = { 4, DT_STRING, 0x09, 0x04 };   /* English (US) */
#if defined(PORT_SOC_STM32F4)
# define USB_BOARD_STRING   "blackpill_f401"
#else
# define USB_BOARD_STRING   "pico2w"
#endif
static const char * const _strings[] = { "nornRTOS", "nornOS console", USB_BOARD_STRING };

/*
 * State
 */

typedef struct setup
{
    uint8_t bmRequestType, bRequest;
    uint16_t wValue, wIndex, wLength;
} setup_t;

static uint32_t _baud = 0;
static uint8_t _lineCoding[7] = { 0x00, 0xC2, 0x01, 0x00, 0, 0, 8 };  /* 115200 8N1 */
static bool _configured, _dtr, _txBusy;
static uint16_t _graceFrames;               /* USB frames (1 ms) left of the grace after DTR rose */
static const uint8_t *_ctrlData;            /* an IN data stage in progress */
static uint16_t _ctrlLeft;
static bool _ctrlZlp;                       /* a short packet still owed to end it */
static uint8_t _ctrlOutExpect;              /* an OUT data stage expected (SET_LINE_CODING) */
static uint8_t _ctrlReq;
static uint8_t _stringBuf[2 + 2 * 32];

/* The transmit ring lives in .noinit: what was written just before a reset (a panic
   report, the last lines of a test) is still there when the next boot brings the port
   up, and is delivered first. The magic says the indices are from a previous life. */
#define TX_RING_MAGIC   0x5452494Eul
static uint8_t _txRing[UART_CFG_USB_TX_RING] __attribute__((section(".noinit")));
static volatile uint16_t _txHead __attribute__((section(".noinit")));
static volatile uint16_t _txTail __attribute__((section(".noinit")));
static uint32_t _txMagic __attribute__((section(".noinit")));
static uint8_t _rxRing[UART_CFG_USB_RX_RING];
static volatile uint16_t _rxHead, _rxTail;
static void (*_rxFn)(uint8_t c, void *arg);
static void *_rxArg;

static void cdc_service(void);

/* UART_CFG_USB_TRACE 1: a ring of the last events (SETUP packets, buffer completions,
   bus resets) for bringing the driver up, read with uart_usbTrace(); zero bytes without. */
#if UART_CFG_USB_TRACE
# define TRACE_N    48u
static uint32_t _trace[TRACE_N];
static uint8_t _traceHead;
static uint32_t _irqCount;
static void trace(uint32_t v) { _trace[_traceHead] = v; _traceHead = (uint8_t)((_traceHead + 1u) % TRACE_N); }
uint8_t uart_usbTrace(uint32_t *pOut, uint8_t max, uint32_t *pIrqs)
{
    uint8_t i, n = 0;
    const rtos_port_cs_t cs = rtos_port_enterCritical();
    for(i = 0; i < TRACE_N  &&  n < max; ++i)
    {
        const uint32_t v = _trace[(_traceHead + i) % TRACE_N];
        if(v != 0)
            pOut[n++] = v;
    }
    for(i = 0; i < TRACE_N; ++i) _trace[i] = 0;
    *pIrqs = _irqCount;
    rtos_port_exitCritical(cs);
    return n;
}
#else
# define trace(v)   ((void)0)
#endif


/*
 * The controller. The header included here defines, all static:
 *   hw_init()              clocks, the controller up, the pull-up on; calls cdc_busReset()
 *   hw_service()           what the controller has to say, as calls of the cdc_* below
 *   hw_ep0Send(data, n)    one packet (0: zero length) IN on endpoint 0
 *   hw_ep0Receive(n)       endpoint 0 ready for an OUT packet of up to n bytes
 *   hw_ep0Stall()          both directions of endpoint 0 stalled until the next SETUP
 *   hw_setAddress(a)       SET_ADDRESS, applied when the controller wants it
 *   hw_configure()         the CDC endpoints after SET_CONFIGURATION (DATA0 again)
 *   hw_txBuffer()          where the next IN packet of the data endpoint is written
 *   hw_txGo(n)             that packet, n bytes, sent
 *   hw_rxArm()             the data OUT endpoint ready for the next packet
 *   hw_frames(on)          the start of frame interrupt (1 ms) on or off
 *   IRQ_USB                the controller's interrupt line
 * and calls back into this file through these.
 */
static void cdc_busReset(void);
static void cdc_setup(const setup_t *s);
static void cdc_ep0InDone(void);
static void cdc_ep0OutDone(const volatile uint8_t *p, uint32_t len);
static void cdc_txDone(void);
static void cdc_rxDone(const volatile uint8_t *p, uint32_t len);
static void cdc_frame(void);

#if defined(PORT_SOC_RP2350)
# include "usb_hw_rp2350.h"
#else
# include "usb_hw_dwc2.h"
#endif

/** The class's state after a bus reset (and at the start). */
static void cdc_busReset(void)
{
    _configured = _dtr = _txBusy = false;
    _graceFrames = 0;
    hw_frames(false);
    _ctrlData = NULL;
    _ctrlLeft = 0;
    _ctrlOutExpect = 0;
}


/*
 * Control transfers
 */

/** Continue (or start) an IN data stage: one packet, then the rest from ep0InDone. */
static void ctrlSendNext(void)
{
    uint32_t n = _ctrlLeft < PACKET ? _ctrlLeft : PACKET;
    hw_ep0Send(_ctrlData, n);
    _ctrlData += n;
    _ctrlLeft = (uint16_t)(_ctrlLeft - n);
    if(n < PACKET)
        _ctrlZlp = false;                       /* a short packet ends the stage by itself */
}

static void ctrlReplyData(const uint8_t *data, uint16_t len, uint16_t wLength)
{
    _ctrlZlp = len < wLength;                   /* shorter than asked: a short packet ends it */
    if(len > wLength)
        len = wLength;
    _ctrlData = data;
    _ctrlLeft = len;
    ctrlSendNext();
}

static void ctrlStatusIn(void)
{
    _ctrlData = NULL;
    _ctrlLeft = 0;
    _ctrlZlp = false;
    hw_ep0Send(NULL, 0);
}

static const uint8_t *stringDescriptor(uint8_t index, uint16_t *pLen)
{
    const char *s;
    uint8_t i, n;
    if(index == 0)
    {
        *pLen = sizeof _langDesc;
        return _langDesc;
    }
    if(index > sizeof _strings / sizeof *_strings)
        return NULL;
    s = _strings[index - 1];
    for(n = 0; s[n] != '\0'  &&  n < 32; ++n)
        ;
    _stringBuf[0] = (uint8_t)(2 + 2 * n);
    _stringBuf[1] = DT_STRING;
    for(i = 0; i < n; ++i)
    {
        _stringBuf[2 + 2 * i] = (uint8_t)s[i];
        _stringBuf[3 + 2 * i] = 0;
    }
    *pLen = _stringBuf[0];
    return _stringBuf;
}

static void cdc_setup(const setup_t *pS)
{
    const setup_t s = *pS;
    trace(0x53000000ul | ((uint32_t)s.bmRequestType << 16) | ((uint32_t)s.bRequest << 8) | (s.wValue & 0xFFu));

    /* Whatever endpoint 0 was doing is over (the controller has cleared its side). */
    _ctrlOutExpect = 0;
    _ctrlData = NULL;
    _ctrlLeft = 0;
    _ctrlZlp = false;
    _ctrlReq = s.bRequest;

    if((s.bmRequestType & REQ_TYPE_MASK) == REQ_TYPE_STANDARD)
    {
        switch(s.bRequest)
        {
        case REQ_GET_DESCRIPTOR:
        {
            const uint8_t type = (uint8_t)(s.wValue >> 8), index = (uint8_t)s.wValue;
            const uint8_t *d = NULL;
            uint16_t len = 0;
            if(type == DT_DEVICE)             { d = _deviceDesc; len = sizeof _deviceDesc; }
            else if(type == DT_CONFIGURATION) { d = _configDesc; len = sizeof _configDesc; }
            else if(type == DT_STRING)        d = stringDescriptor(index, &len);
            if(d != NULL)
                ctrlReplyData(d, len, s.wLength);
            else
                hw_ep0Stall();                     /* qualifier, BOS, ...: a full speed device has none */
            break;
        }
        case REQ_SET_ADDRESS:
            hw_setAddress((uint8_t)s.wValue);
            ctrlStatusIn();
            break;
        case REQ_SET_CONFIGURATION:
            _configured = (uint8_t)s.wValue != 0;
            if(_configured)
            {
                hw_configure();
                _txBusy = false;
                hw_rxArm();
            }
            ctrlStatusIn();
            break;
        case REQ_GET_CONFIGURATION:
        {
            static uint8_t cfg;
            cfg = _configured ? 1 : 0;
            ctrlReplyData(&cfg, 1, s.wLength);
            break;
        }
        case REQ_GET_STATUS:
        {
            static const uint8_t status[2] = { 0, 0 };
            ctrlReplyData(status, 2, s.wLength);
            break;
        }
        case REQ_GET_INTERFACE:
        {
            static const uint8_t alt = 0;
            ctrlReplyData(&alt, 1, s.wLength);
            break;
        }
        case REQ_CLEAR_FEATURE:
        case REQ_SET_FEATURE:
        case REQ_SET_INTERFACE:
            ctrlStatusIn();
            break;
        default:
            hw_ep0Stall();
            break;
        }
    }
    else if((s.bmRequestType & REQ_TYPE_MASK) == REQ_TYPE_CLASS)
    {
        switch(s.bRequest)
        {
        case CDC_SET_LINE_CODING:
            _ctrlOutExpect = (uint8_t)(s.wLength < sizeof _lineCoding ? s.wLength : sizeof _lineCoding);
            hw_ep0Receive(_ctrlOutExpect);      /* the 7 bytes come on EP0 OUT, then our status IN */
            break;
        case CDC_GET_LINE_CODING:
            ctrlReplyData(_lineCoding, sizeof _lineCoding, s.wLength);
            break;
        case CDC_SET_CONTROL_LINE_STATE:
            if((s.wValue & 1u) != 0  &&  !_dtr)
            {
                _graceFrames = UART_CFG_USB_DTR_GRACE_US / 1000ul;
                hw_frames(true);                /* frames tick the grace period down */
            }
            _dtr = (s.wValue & 1u) != 0;
            ctrlStatusIn();
            break;
        default:
            hw_ep0Stall();
            break;
        }
    }
    else
        hw_ep0Stall();
}

static void cdc_ep0InDone(void)
{
    if(_ctrlLeft > 0)
        ctrlSendNext();                         /* more of the data stage */
    else if(_ctrlZlp)
    {
        _ctrlZlp = false;                       /* a whole number of packets, shorter than asked */
        hw_ep0Send(NULL, 0);
    }
    else if(_ctrlData != NULL)
    {
        _ctrlData = NULL;
        hw_ep0Receive(0);                       /* the host's status stage: a zero length OUT */
    }
}

static void cdc_ep0OutDone(const volatile uint8_t *p, uint32_t len)
{
    if(_ctrlOutExpect != 0)
    {
        uint8_t i;
        for(i = 0; i < _ctrlOutExpect  &&  i < len; ++i)
            _lineCoding[i] = p[i];
        _ctrlOutExpect = 0;
        ctrlStatusIn();
        if(_ctrlReq == CDC_SET_LINE_CODING)
        {
            const uint32_t rate = (uint32_t)_lineCoding[0] | ((uint32_t)_lineCoding[1] << 8)
                                  | ((uint32_t)_lineCoding[2] << 16) | ((uint32_t)_lineCoding[3] << 24);
            _baud = rate;
            if(rate == 1200ul)
                rtos_port_resetToBootloader();
        }
    }
    /* else: the status stage of an IN transfer, nothing to do */
}


/*
 * Data
 */

static void txKick(void)
{
    volatile uint8_t * const pkt = hw_txBuffer();
    uint16_t tail = _txTail, n = 0;
    if(_txBusy  ||  !_configured  ||  !_dtr  ||  tail == _txHead)
        return;
    if(_graceFrames != 0)
        return;
    hw_frames(false);                           /* the grace is over, no more frame interrupts */
    while(tail != _txHead  &&  n < PACKET)
    {
        pkt[n++] = _txRing[tail];
        tail = (uint16_t)((tail + 1u) % UART_CFG_USB_TX_RING);
    }
    _txTail = tail;
    _txBusy = true;
    hw_txGo(n);
}

static void cdc_txDone(void)
{
    _txBusy = false;
    txKick();
}

static void cdc_frame(void)
{
    if(_graceFrames != 0)
        -- _graceFrames;                        /* the frames count the grace down: no timer needed */
}

static void cdc_rxDone(const volatile uint8_t *p, uint32_t len)
{
    uint32_t i;
    for(i = 0; i < len; ++i)
    {
        const uint8_t c = p[i];
        if(_rxFn != NULL)
            _rxFn(c, _rxArg);
        else
        {
            const uint16_t next = (uint16_t)((_rxHead + 1u) % UART_CFG_USB_RX_RING);
            if(next != _rxTail)
            {
                _rxRing[_rxHead] = c;
                _rxHead = next;
            }
        }
    }
    hw_rxArm();
}

/** Everything the controller has to say, then whatever the ring holds. Interrupts masked
    by the caller (the dispatcher or a critical section). */
static void cdc_service(void)
{
    hw_service();
    txKick();
}

static void usbIsr(void)
{
#if UART_CFG_USB_TRACE
    ++ _irqCount;
#endif
    cdc_service();
}


/*
 * The uart.h API
 */

uint32_t uart_currentBaud(void)
{
    return _baud != 0 ? _baud : UART_BAUD_DEFAULT;
}

void uart_init(uint32_t baud)
{
    static bool up;
    rtos_port_cs_t cs;
    (void)baud;                                 /* the host decides; see uart_currentBaud */
    if(up)
        return;
    cs = rtos_port_enterCritical();
    up = true;
#if defined(PORT_CFG_BLACKBOX) && PORT_CFG_BLACKBOX
    { void rtos_port_bbMark(uint32_t m); rtos_port_bbMark(0xAA); }
#endif
    if(_txMagic != TX_RING_MAGIC  ||  _txHead >= UART_CFG_USB_TX_RING  ||  _txTail >= UART_CFG_USB_TX_RING)
    {
        _txHead = _txTail = 0;              /* a fresh power-up: nothing from before */
        _txMagic = TX_RING_MAGIC;
    }
    hw_init();
    rtos_port_attachInterrupt(IRQ_USB, usbIsr);
#if defined(PORT_CFG_BLACKBOX) && PORT_CFG_BLACKBOX
    { void rtos_port_bbMark(uint32_t m); rtos_port_bbMark(0xAB); }
#endif
    rtos_port_exitCritical(cs);
}

void uart_putc(char c)
{
    const uint32_t start = soc_nowUs();
    for(;;)
    {
        rtos_port_cs_t cs = rtos_port_enterCritical();
        const uint16_t next = (uint16_t)((_txHead + 1u) % UART_CFG_USB_TX_RING);
        if(next != _txTail)
        {
            _txRing[_txHead] = (uint8_t)c;
            _txHead = next;
            txKick();
            rtos_port_exitCritical(cs);
            return;
        }
        /* Full: a listening host gets a moment to drain it, nobody listening or the
           moment over, the byte is dropped, as a line nobody reads would lose it. */
        cdc_service();
        rtos_port_exitCritical(cs);
        if(!_dtr  ||  (uint32_t)(soc_nowUs() - start) > UART_CFG_USB_TX_WAIT_MS * 1000ul)
            return;
    }
}

int16_t uart_getc(void)
{
    rtos_port_cs_t cs = rtos_port_enterCritical();
    int16_t c = -1;
    cdc_service();
    if(_rxTail != _rxHead)
    {
        c = _rxRing[_rxTail];
        _rxTail = (uint16_t)((_rxTail + 1u) % UART_CFG_USB_RX_RING);
    }
    rtos_port_exitCritical(cs);
    return c;
}

void uart_onReceive(void (*fn)(uint8_t c, void *arg), void *arg)
{
    const rtos_port_cs_t cs = rtos_port_enterCritical();
    _rxArg = arg;
    _rxFn = fn;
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

/** Wait until the ring is empty and the last packet is away, when a host is reading. */
void uart_flush(void)
{
    const uint32_t start = soc_nowUs();
    for(;;)
    {
        bool done;
        rtos_port_cs_t cs = rtos_port_enterCritical();
        cdc_service();
        done = (_txTail == _txHead  &&  !_txBusy)  ||  !_dtr;
        rtos_port_exitCritical(cs);
        if(done  ||  (uint32_t)(soc_nowUs() - start) > UART_CFG_USB_TX_WAIT_MS * 1000ul)
            return;
    }
}

#else
typedef int usb_cdc_unused_t;
#endif  /* (PORT_SOC_RP2350 || PORT_SOC_STM32F4) && UART_CFG_USB_CDC */
