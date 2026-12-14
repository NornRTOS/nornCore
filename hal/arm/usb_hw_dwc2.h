/**
 * @file usb_hw_dwc2.h
 * Synopsys' DWC2 OTG core as the STM32F4's OTG_FS device (RM0368 22) under
 * hal/arm/usb_cdc.c: included by it once, every function static. The controller's half of
 * the interface usb_cdc.c lists ("The controller").
 *
 * How the core differs from the RP2350's controller: received packets (SETUP and OUT
 * alike) land in one shared receive FIFO and are popped word by word on its "level"
 * interrupt (RXFLVL) into a buffer of ours, their completion comes afterwards as the OUT
 * endpoint's transfer-complete; an IN packet is a transfer size, an enable and words
 * pushed into the endpoint's own transmit FIFO; the DATA0/1 toggles are the core's; the
 * new address takes effect at once (the status stage still goes out at the old one, the
 * core sees to that). The embedded full speed PHY, VBUS sensing off (the Black Pill does
 * not wire VBUS to PA9), the pull-up is the core's own (DCTL.SDIS clear).
 *
 * FIFO RAM (1.25 KB = 320 words): receive 128 words, then a transmit FIFO per IN endpoint
 * in use: 0 (control, 16 words = one packet), 1 (notifications, 16), 2 (data, 32 = two
 * packets).
 */

#include "gpio.h"

#define IRQ_USB             IRQ_OTG_FS

/* Core global registers (RM0368 22.16.2) */
#define OTG_REG(off)        PORT_REG(SOC_OTGFS_BASE + (off))
#define OTG_GAHBCFG         OTG_REG(0x008)
#define OTG_GUSBCFG         OTG_REG(0x00C)
#define OTG_GRSTCTL         OTG_REG(0x010)
#define OTG_GINTSTS         OTG_REG(0x014)
#define OTG_GINTMSK         OTG_REG(0x018)
#define OTG_GRXSTSP         OTG_REG(0x020)
#define OTG_GRXFSIZ         OTG_REG(0x024)
#define OTG_DIEPTXF0        OTG_REG(0x028)
#define OTG_GCCFG           OTG_REG(0x038)
#define OTG_DIEPTXF(n)      OTG_REG(0x104 + 4u * ((n) - 1u))
#define GAHBCFG_GINT        (1ul << 0)
#define GUSBCFG_PHYSEL      (1ul << 6)
#define GUSBCFG_SRPCAP      (1ul << 8)
#define GUSBCFG_HNPCAP      (1ul << 9)
#define GUSBCFG_TRDT(v)     ((uint32_t)(v) << 10)
#define GUSBCFG_TRDT_MASK   (0xFul << 10)
#define GUSBCFG_FDMOD       (1ul << 30)
#define GRSTCTL_CSRST       (1ul << 0)
#define GRSTCTL_RXFFLSH     (1ul << 4)
#define GRSTCTL_TXFFLSH     (1ul << 5)
#define GRSTCTL_TXFNUM_ALL  (0x10ul << 6)
#define GRSTCTL_AHBIDL      (1ul << 31)
#define GINT_CMOD           (1ul << 0)
#define GINT_SOF            (1ul << 3)
#define GINT_RXFLVL         (1ul << 4)
#define GINT_USBSUSP        (1ul << 11)
#define GINT_USBRST         (1ul << 12)
#define GINT_ENUMDNE        (1ul << 13)
#define GINT_IEPINT         (1ul << 18)
#define GINT_OEPINT         (1ul << 19)
#define GRXSTS_EPNUM(v)     ((v) & 0xFul)
#define GRXSTS_BCNT(v)      (((v) >> 4) & 0x7FFul)
#define GRXSTS_PKTSTS(v)    (((v) >> 17) & 0xFul)
#define PKTSTS_OUT_DATA     2u
#define PKTSTS_SETUP_DATA   6u
#define GCCFG_PWRDWN        (1ul << 16)
#define GCCFG_NOVBUSSENS    (1ul << 21)

/* Device registers (RM0368 22.16.4) */
#define OTG_DCFG            OTG_REG(0x800)
#define OTG_DCTL            OTG_REG(0x804)
#define OTG_DIEPMSK         OTG_REG(0x810)
#define OTG_DOEPMSK         OTG_REG(0x814)
#define OTG_DAINT           OTG_REG(0x818)
#define OTG_DAINTMSK        OTG_REG(0x81C)
#define OTG_DIEPCTL(n)      OTG_REG(0x900 + 0x20u * (n))
#define OTG_DIEPINT(n)      OTG_REG(0x908 + 0x20u * (n))
#define OTG_DIEPTSIZ(n)     OTG_REG(0x910 + 0x20u * (n))
#define OTG_DOEPCTL(n)      OTG_REG(0xB00 + 0x20u * (n))
#define OTG_DOEPINT(n)      OTG_REG(0xB08 + 0x20u * (n))
#define OTG_DOEPTSIZ(n)     OTG_REG(0xB10 + 0x20u * (n))
#define OTG_PCGCCTL         OTG_REG(0xE00)
#define OTG_FIFO(n)         OTG_REG(0x1000 + 0x1000u * (n))
#define DCFG_DSPD_FS        (3ul << 0)
#define DCFG_DAD_MASK       (0x7Ful << 4)
#define DCTL_SDIS           (1ul << 1)
#define DCTL_CGINAK         (1ul << 8)
#define EPCTL_MPSIZ(n)      ((uint32_t)(n))
#define EPCTL_USBAEP        (1ul << 15)
#define EPCTL_EPTYP(t)      ((uint32_t)(t) << 18)
#define EPCTL_STALL         (1ul << 21)
#define EPCTL_TXFNUM(n)     ((uint32_t)(n) << 22)
#define EPCTL_CNAK          (1ul << 26)
#define EPCTL_SNAK          (1ul << 27)
#define EPCTL_SD0PID        (1ul << 28)
#define EPCTL_EPENA         (1ul << 31)
#define EPINT_XFRC          (1ul << 0)
#define DOEPINT_STUP        (1ul << 3)
#define EPTSIZ_PKTCNT(n)    ((uint32_t)(n) << 19)
#define DOEPTSIZ0_STUPCNT3  (3ul << 29)


static uint32_t _ep0Buf[PACKET / 4u];      /* SETUP packets and OUT data of endpoint 0 */
static uint32_t _rxBuf[PACKET / 4u];       /* OUT data of the data endpoint */
static uint32_t _txBuf[PACKET / 4u];       /* the next IN packet of the data endpoint */
static uint8_t _ep0Len, _rxLen;
static setup_t _setup;

static void fifoPush(uint8_t ep, const uint8_t *data, uint32_t n)
{
    uint32_t i;
    for(i = 0; i < n; i += 4u)
    {
        uint32_t w = data[i];
        if(i + 1u < n) w |= (uint32_t)data[i + 1u] << 8;
        if(i + 2u < n) w |= (uint32_t)data[i + 2u] << 16;
        if(i + 3u < n) w |= (uint32_t)data[i + 3u] << 24;
        OTG_FIFO(ep) = w;
    }
}

/** One packet IN: the size and a packet count of one, the endpoint enabled and its NAK
    cleared, then the words (RM0368 22.17.6 "IN data transfers"). */
static void sendIn(uint8_t ep, const uint8_t *data, uint32_t n)
{
    OTG_DIEPTSIZ(ep) = EPTSIZ_PKTCNT(1) | n;
    OTG_DIEPCTL(ep) |= EPCTL_EPENA | EPCTL_CNAK;
    fifoPush(ep, data, n);
}

/** Endpoint 0 OUT enabled for one packet, three SETUPs allowed back to back. */
static void ep0OutArm(void)
{
    OTG_DOEPTSIZ(0) = DOEPTSIZ0_STUPCNT3 | EPTSIZ_PKTCNT(1) | PACKET;
    OTG_DOEPCTL(0) |= EPCTL_EPENA | EPCTL_CNAK;
}

static void hw_ep0Send(const uint8_t *data, uint32_t n)
{
    sendIn(0, data, n);
}

static void hw_ep0Receive(uint32_t n)
{
    (void)n;                                    /* a whole packet is always allowed */
    ep0OutArm();
}

static void hw_ep0Stall(void)
{
    OTG_DIEPCTL(0) |= EPCTL_STALL;              /* the core clears both at the next SETUP */
    OTG_DOEPCTL(0) |= EPCTL_STALL;
}

static void hw_setAddress(uint8_t address)
{
    OTG_DCFG = (OTG_DCFG & ~DCFG_DAD_MASK) | ((uint32_t)address << 4);
}

static inline volatile uint8_t *hw_txBuffer(void)
{
    return (volatile uint8_t *)_txBuf;
}

static void hw_txGo(uint32_t n)
{
    uint32_t i;
    OTG_DIEPTSIZ(EP_DATA) = EPTSIZ_PKTCNT(1) | n;
    OTG_DIEPCTL(EP_DATA) |= EPCTL_EPENA | EPCTL_CNAK;
    for(i = 0; i < (n + 3u) / 4u; ++i)
        OTG_FIFO(EP_DATA) = _txBuf[i];
}

static void hw_rxArm(void)
{
    OTG_DOEPTSIZ(EP_DATA) = EPTSIZ_PKTCNT(1) | PACKET;
    OTG_DOEPCTL(EP_DATA) |= EPCTL_EPENA | EPCTL_CNAK;
}

static void hw_frames(bool on)
{
    if(on)
        OTG_GINTMSK |= GINT_SOF;
    else
        OTG_GINTMSK &= ~GINT_SOF;
}

static void hw_configure(void)
{
    OTG_DIEPCTL(EP_NOTIFY) = EPCTL_USBAEP | EPCTL_EPTYP(3) | EPCTL_TXFNUM(EP_NOTIFY) | EPCTL_SD0PID | EPCTL_MPSIZ(8);
    OTG_DIEPCTL(EP_DATA) = EPCTL_USBAEP | EPCTL_EPTYP(2) | EPCTL_TXFNUM(EP_DATA) | EPCTL_SD0PID | EPCTL_MPSIZ(PACKET);
    OTG_DOEPCTL(EP_DATA) = EPCTL_USBAEP | EPCTL_EPTYP(2) | EPCTL_SD0PID | EPCTL_MPSIZ(PACKET);
    OTG_DAINTMSK |= (1ul << EP_DATA) | (1ul << (16u + EP_DATA));
}

static void fifoFlush(void)
{
    OTG_GRSTCTL = GRSTCTL_TXFFLSH | GRSTCTL_TXFNUM_ALL;
    while(OTG_GRSTCTL & GRSTCTL_TXFFLSH)
        ;
    OTG_GRSTCTL = GRSTCTL_RXFFLSH;
    while(OTG_GRSTCTL & GRSTCTL_RXFFLSH)
        ;
}

/** USB reset from the host (RM0368 22.17.5 "Endpoint initialization on USB reset"):
    every OUT endpoint NAKing, only endpoint 0's interrupts, address 0, endpoint 0 ready
    for SETUP packets. */
static void hw_busReset(void)
{
    uint8_t ep;
    for(ep = 0; ep < 4u; ++ep)
    {
        OTG_DOEPCTL(ep) = EPCTL_SNAK;
        OTG_DIEPINT(ep) = 0xFFFFFFFFul;
        OTG_DOEPINT(ep) = 0xFFFFFFFFul;
    }
    for(ep = 1; ep < 4u; ++ep)
        OTG_DIEPCTL(ep) = 0;
    fifoFlush();
    OTG_DAINTMSK = (1ul << 0) | (1ul << 16);
    OTG_DOEPMSK = EPINT_XFRC | DOEPINT_STUP;
    OTG_DIEPMSK = EPINT_XFRC;
    OTG_DCFG &= ~DCFG_DAD_MASK;
    OTG_DOEPTSIZ(0) = DOEPTSIZ0_STUPCNT3 | EPTSIZ_PKTCNT(1) | PACKET;
}

/** The 48 MHz is the PLL's Q output (soc_stm32f4.c); the pins, the core's soft reset, device
    mode, the PHY on, the FIFOs, the interrupts, and the pull-up. */
static inline __attribute__((always_inline)) void hw_init(void)
{
    uint32_t t0;

    /* First off the bus (an SE0 on D+): the host forgets whatever answered here before,
       the ROM's DFU loader that jumped to us or the image before a reset, and enumerates
       us afresh. Before the core is touched, so that its PHY has no say over the pin. */
    soc_usbSe0();
    RCC_AHB2ENR |= RCC_AHB2_OTGFS;
    (void)RCC_AHB2ENR;
    gpio_stm32Alternate(GPIO_PORT_A * 16u + 11u, 10u, 0u);    /* DM, AF10 */
    gpio_stm32Alternate(GPIO_PORT_A * 16u + 12u, 10u, 0u);    /* DP */

    while((OTG_GRSTCTL & GRSTCTL_AHBIDL) == 0)
        ;
    OTG_GRSTCTL = GRSTCTL_CSRST;
    while(OTG_GRSTCTL & GRSTCTL_CSRST)
        ;
    while((OTG_GRSTCTL & GRSTCTL_AHBIDL) == 0)
        ;

    /* Device mode forced (takes effect after 25 ms, RM0368 22.16.2 FDMOD), the embedded PHY,
       the turnaround time for an AHB above 32 MHz (6, table 132), no SRP or HNP. */
    OTG_GUSBCFG = (OTG_GUSBCFG & ~(GUSBCFG_TRDT_MASK | GUSBCFG_SRPCAP | GUSBCFG_HNPCAP))
                | GUSBCFG_FDMOD | GUSBCFG_PHYSEL | GUSBCFG_TRDT(6);
    t0 = soc_nowUs();
    while((uint32_t)(soc_nowUs() - t0) < 25000ul  ||  (OTG_GINTSTS & GINT_CMOD) != 0)
        ;
    OTG_PCGCCTL = 0;
    OTG_DCTL |= DCTL_SDIS;                      /* off the bus until the end (below) */
    OTG_GCCFG = GCCFG_PWRDWN | GCCFG_NOVBUSSENS;
    OTG_DCFG = DCFG_DSPD_FS;

    OTG_GRXFSIZ = 128u;
    OTG_DIEPTXF0 = (16ul << 16) | 128u;
    OTG_DIEPTXF(1) = (16ul << 16) | 144u;
    OTG_DIEPTXF(2) = (32ul << 16) | 160u;

    hw_busReset();
    cdc_busReset();
    OTG_GINTSTS = 0xFFFFFFFFul;
    OTG_GINTMSK = GINT_USBRST | GINT_ENUMDNE | GINT_RXFLVL | GINT_IEPINT | GINT_OEPINT;
    OTG_GAHBCFG = GAHBCFG_GINT;
    OTG_DCTL &= ~DCTL_SDIS;
}

/** The receive FIFO's next entry into our buffers: a SETUP packet's eight bytes, or an OUT
    packet of endpoint 0 or the data endpoint; the other entries (transfer and setup stage
    complete) carry no data and come back as endpoint interrupts. */
static void rxPop(void)
{
    const uint32_t st = OTG_GRXSTSP;
    const uint32_t n = GRXSTS_BCNT(st), ep = GRXSTS_EPNUM(st);
    uint32_t *dst = NULL, i;
    switch(GRXSTS_PKTSTS(st))
    {
    case PKTSTS_SETUP_DATA:
        dst = _ep0Buf;
        break;
    case PKTSTS_OUT_DATA:
        dst = ep == 0 ? _ep0Buf : _rxBuf;
        if(ep == 0) _ep0Len = (uint8_t)n; else _rxLen = (uint8_t)n;
        break;
    default:
        break;
    }
    for(i = 0; i < (n + 3u) / 4u; ++i)
    {
        const uint32_t w = OTG_FIFO(0);
        if(dst != NULL  &&  i < PACKET / 4u)
            dst[i] = w;
    }
    if(GRXSTS_PKTSTS(st) == PKTSTS_SETUP_DATA)
    {
        const uint8_t *p = (const uint8_t *)_ep0Buf;
        _setup.bmRequestType = p[0];
        _setup.bRequest = p[1];
        _setup.wValue = (uint16_t)(p[2] | (p[3] << 8));
        _setup.wIndex = (uint16_t)(p[4] | (p[5] << 8));
        _setup.wLength = (uint16_t)(p[6] | (p[7] << 8));
    }
}

static inline __attribute__((always_inline)) void hw_service(void)
{
    const uint32_t ints = OTG_GINTSTS & OTG_GINTMSK;

    if(ints & GINT_USBRST)
    {
        OTG_GINTSTS = GINT_USBRST;
        trace(0x52000000ul);
        hw_busReset();
        cdc_busReset();
    }
    if(ints & GINT_ENUMDNE)
    {
        /* Full speed: endpoint 0 at 64 bytes (MPSIZ 0), the global IN NAK let go, endpoint
           0 receiving. */
        OTG_GINTSTS = GINT_ENUMDNE;
        OTG_DIEPCTL(0) = EPCTL_MPSIZ(0);
        OTG_DCTL |= DCTL_CGINAK;
        ep0OutArm();
    }
    while(OTG_GINTSTS & GINT_RXFLVL)
        rxPop();
    if(ints & GINT_SOF)
    {
        OTG_GINTSTS = GINT_SOF;
        cdc_frame();
    }
    if(ints & GINT_OEPINT)
    {
        const uint32_t daint = OTG_DAINT;
        if(daint & (1ul << 16))
        {
            const uint32_t e = OTG_DOEPINT(0);
            OTG_DOEPINT(0) = e;
            if(e & DOEPINT_STUP)
            {
                cdc_setup(&_setup);
                ep0OutArm();                    /* a data or status OUT stage, or the next SETUP */
            }
            else if(e & EPINT_XFRC)
            {
                cdc_ep0OutDone((const volatile uint8_t *)_ep0Buf, _ep0Len);
                _ep0Len = 0;
                ep0OutArm();
            }
        }
        if(daint & (1ul << (16u + EP_DATA)))
        {
            const uint32_t e = OTG_DOEPINT(EP_DATA);
            OTG_DOEPINT(EP_DATA) = e;
            if(e & EPINT_XFRC)
                cdc_rxDone((const volatile uint8_t *)_rxBuf, _rxLen);
        }
    }
    if(ints & GINT_IEPINT)
    {
        const uint32_t daint = OTG_DAINT;
        if(daint & (1ul << 0))
        {
            const uint32_t e = OTG_DIEPINT(0);
            OTG_DIEPINT(0) = e;
            if(e & EPINT_XFRC)
                cdc_ep0InDone();
        }
        if(daint & (1ul << EP_DATA))
        {
            const uint32_t e = OTG_DIEPINT(EP_DATA);
            OTG_DIEPINT(EP_DATA) = e;
            if(e & EPINT_XFRC)
                cdc_txDone();
        }
    }
}

/** After a Stop (hal/arm/power_stm32f4.c): the controller's clock stopped with the PLL and
    the host saw a device that no longer answered; hw_init takes it off the bus for
    UART_CFG_USB_DETACH_MS (soc_usbSe0) and attaches it afresh, the host enumerates it
    again, the rings keep what they hold. Inside a critical section. */
void uart_usbRestart(void);
void uart_usbRestart(void)
{
    hw_init();
}
