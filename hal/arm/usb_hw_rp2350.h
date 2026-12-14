/**
 * @file usb_hw_rp2350.h
 * The RP2350's USB device controller (datasheet 12.7) under hal/arm/usb_cdc.c: included
 * by it once, every function static, so that the class layer and this one compile as one
 * unit. The controller's half of the interface usb_cdc.c lists ("The controller"):
 * buffers in the 4 KB DPRAM, a control word per buffer with the DATA0/1 toggle kept here,
 * endpoint 0's buffer shared by both directions, the address applied after the status
 * stage of SET_ADDRESS.
 */

#define IRQ_USB             IRQ_USBCTRL
#define DPRAM_OUT_BUF       (USB_DPRAM_DATA)            /* endpoint 2 OUT */
#define DPRAM_IN_BUF        (USB_DPRAM_DATA + PACKET)   /* endpoint 2 IN */
#define DPRAM_NOTIFY_BUF    (USB_DPRAM_DATA + 2u * PACKET)

static uint8_t _address, _setAddressPending;
static uint8_t _pidIn[3], _pidOut[3];      /* next DATA PID per endpoint */

static void dpramCopyIn(uint32_t dst, const uint8_t *src, uint32_t n)
{
    volatile uint8_t *d = (volatile uint8_t *)dst;
    while(n-- > 0)
        *d++ = *src++;
}

/** Hand a buffer to the controller: the control word without AVAILABLE first, a few
    cycles, then AVAILABLE, as the datasheet asks (12.7.2 "Buffer control"). */
static void bufferGo(uint8_t ep, bool in, uint32_t ctrl)
{
    uint8_t * const pid = in ? &_pidIn[ep] : &_pidOut[ep];
    volatile uint32_t i;
    ctrl |= *pid ? USB_BUF_CTRL_DATA1 : 0u;
    *pid ^= 1u;
    USB_DPRAM_BUF_CTRL(ep, in) = ctrl;
    for(i = 0; i < 4; ++i)
        ;
    USB_DPRAM_BUF_CTRL(ep, in) = ctrl | USB_BUF_CTRL_AVAILABLE;
}

static void hw_ep0Send(const uint8_t *data, uint32_t n)
{
    if(n > 0)
        dpramCopyIn(USB_DPRAM_EP0_BUF, data, n);
    bufferGo(0, true, USB_BUF_CTRL_FULL | USB_BUF_CTRL_LAST | n);
}

static void hw_ep0Receive(uint32_t n)
{
    bufferGo(0, false, n);
}

static void hw_ep0Stall(void)
{
    USB_EP_STALL_ARM = 3u;                      /* EP0 IN and OUT */
    USB_DPRAM_BUF_CTRL(0, true) = USB_BUF_CTRL_STALL;
    USB_DPRAM_BUF_CTRL(0, false) = USB_BUF_CTRL_STALL;
}

/** SET_ADDRESS: the controller answers at address 0 until the status stage is done. */
static void hw_setAddress(uint8_t address)
{
    _address = address;
    _setAddressPending = 1;
}

static inline volatile uint8_t *hw_txBuffer(void)
{
    return (volatile uint8_t *)DPRAM_IN_BUF;
}

static void hw_txGo(uint32_t n)
{
    bufferGo(EP_DATA, true, USB_BUF_CTRL_FULL | USB_BUF_CTRL_LAST | n);
}

static void hw_rxArm(void)
{
    bufferGo(EP_DATA, false, PACKET);
}

static void hw_frames(bool on)
{
    if(on)
        SOC_SET(SOC_USB_REGS_BASE + 0x90) = USB_INT_DEV_SOF;
    else
        SOC_CLR(SOC_USB_REGS_BASE + 0x90) = USB_INT_DEV_SOF;
}

static void hw_configure(void)
{
    USB_DPRAM_EP_CTRL(EP_NOTIFY, true) = USB_EP_CTRL_ENABLE | USB_EP_CTRL_INT_PER_BUFF
                                         | (3ul << USB_EP_CTRL_TYPE_LSB) | (DPRAM_NOTIFY_BUF - SOC_USB_DPRAM_BASE);
    USB_DPRAM_EP_CTRL(EP_DATA, false) = USB_EP_CTRL_ENABLE | USB_EP_CTRL_INT_PER_BUFF
                                        | (2ul << USB_EP_CTRL_TYPE_LSB) | (DPRAM_OUT_BUF - SOC_USB_DPRAM_BASE);
    USB_DPRAM_EP_CTRL(EP_DATA, true) = USB_EP_CTRL_ENABLE | USB_EP_CTRL_INT_PER_BUFF
                                       | (2ul << USB_EP_CTRL_TYPE_LSB) | (DPRAM_IN_BUF - SOC_USB_DPRAM_BASE);
    _pidIn[EP_NOTIFY] = _pidIn[EP_DATA] = _pidOut[EP_DATA] = 0;
}

static void hw_busReset(void)
{
    _address = 0;
    _setAddressPending = 0;
    USB_ADDR_ENDP = 0;
}

/** PLL_USB at 48 MHz onto clk_usb, the controller out of reset, the DPRAM cleared, the
    PHY muxed in, VBUS forced present (the board does not wire it), full speed pull-up. */
static void hw_init(void)
{
    volatile uint32_t *p = (volatile uint32_t *)SOC_USB_DPRAM_BASE;
    uint32_t i;

    /* PLL_USB: 12 MHz * 40 / 5 / 2 = 48 MHz; the port's start with its bounded, retried
       lock wait (a PLL that will not lock must not hang the board). */
    if(!rtos_port_pllStart(SOC_PLL_USB_BASE, RESET_PLL_USB, 40, 5, 2))
    {
#if defined(PORT_CFG_BLACKBOX) && PORT_CFG_BLACKBOX
        void rtos_port_bbMark(uint32_t m); rtos_port_bbMark(0xAE);
#endif
        return;                                     /* no 48 MHz: no USB; the application runs on */
    }
    CLK_USB_DIV = 1ul << CLK_DIV_INT_LSB;
    CLK_USB_CTRL = CLK_CTRL_ENABLE | CLK_USB_AUXSRC_PLL_USB;

    SOC_SET(RESETS_RESET) = RESET_USBCTRL;
    SOC_CLR(RESETS_RESET) = RESET_USBCTRL;
    while((RESETS_RESET_DONE & RESET_USBCTRL) == 0)
        ;
    for(i = 0; i < USB_DPRAM_SIZE / 4u; ++i)
        p[i] = 0;

    USB_MUXING = USB_MUXING_TO_PHY | USB_MUXING_SOFTCON;
    USB_PWR = USB_PWR_VBUS_DETECT | USB_PWR_VBUS_DETECT_OVERRIDE_EN;
    USB_MAIN_CTRL = USB_MAIN_CTRL_CONTROLLER_EN;
    USB_SIE_CTRL = USB_SIE_CTRL_EP0_INT_1BUF;
    USB_INTE = USB_INT_BUFF_STATUS | USB_INT_BUS_RESET | USB_INT_SETUP_REQ;
    hw_busReset();
    cdc_busReset();
    SOC_SET(SOC_USB_REGS_BASE + 0x4c) = USB_SIE_CTRL_PULLUP_EN;
}

#ifndef UART_CFG_USB_DETACH_MS
# define UART_CFG_USB_DETACH_MS 150u
#endif
/** After a sleep that stopped the clocks (hal/arm/power.c): the pull-up let go long enough
    for the host to see the detachment, then PLL_USB, the controller and the endpoints as at
    boot; the host enumerates afresh, the rings keep what they hold and the backlog waits
    for DTR. The block's reset alone drops the pull-up for microseconds, which no host
    notices, and 10 ms was missed by a laptop's hub about one time in five (2026-12-10),
    leaving the controller at address 0 with a host that still talked to the old address:
    UART_CFG_USB_DETACH_MS of TIMER0 (running again by now), the hosts' own debounce time.
    Inside a critical section. */
void uart_usbRestart(void);
void uart_usbRestart(void)
{
    const uint32_t t0 = soc_nowUs();
    SOC_CLR(SOC_USB_REGS_BASE + 0x4c) = USB_SIE_CTRL_PULLUP_EN;
    while((uint32_t)(soc_nowUs() - t0) < UART_CFG_USB_DETACH_MS * 1000ul)
        ;
    hw_init();
}

/** Before a deep sleep (hal/arm/power.c): the pull-up let go, and UART_CFG_USB_DETACH_MS
    for the host to see it. A console left attached stays on the bus through the sleep
    (the host logs no detachment; the PHY seems to keep its state while the core is off),
    the boot after it drops the pull-up for microseconds only, and a host that missed that
    keeps talking to the old address of a device now at address 0 (2026-12-14, sleeps of
    5 s: one enumeration for three wake-ups and the console gone; three for three since). */
void uart_usbDetach(void);
void uart_usbDetach(void)
{
    const uint32_t t0 = soc_nowUs();
    SOC_CLR(SOC_USB_REGS_BASE + 0x4c) = USB_SIE_CTRL_PULLUP_EN;
    while((uint32_t)(soc_nowUs() - t0) < UART_CFG_USB_DETACH_MS * 1000ul)
        ;
}

/** Everything the controller has to say, in order: a bus reset, a SETUP packet (endpoint
    0's buffers, completions and stall cleared first, both stages from DATA1), a frame, the
    buffers that completed. */
static inline __attribute__((always_inline)) void hw_service(void)
{
    const uint32_t ints = USB_INTS;

    if(ints & USB_INT_BUS_RESET)
    {
        SOC_CLR(SOC_USB_REGS_BASE + 0x50) = USB_SIE_STATUS_BUS_RESET;
        trace(0x52000000ul);
        hw_busReset();
        cdc_busReset();
    }
    if(ints & USB_INT_SETUP_REQ)
    {
        const volatile uint8_t *p = (const volatile uint8_t *)USB_DPRAM_SETUP;
        setup_t s;
        SOC_CLR(SOC_USB_REGS_BASE + 0x50) = USB_SIE_STATUS_SETUP_REC;
        s.bmRequestType = p[0];
        s.bRequest = p[1];
        s.wValue = (uint16_t)(p[2] | (p[3] << 8));
        s.wIndex = (uint16_t)(p[4] | (p[5] << 8));
        s.wLength = (uint16_t)(p[6] | (p[7] << 8));
        USB_DPRAM_BUF_CTRL(0, true) = 0;
        USB_DPRAM_BUF_CTRL(0, false) = 0;
        SOC_CLR(SOC_USB_REGS_BASE + 0x58) = 3u;
        _pidIn[0] = 1;
        _pidOut[0] = 1;
        cdc_setup(&s);
    }
    if(ints & USB_INT_DEV_SOF)
    {
        (void)USB_SOF_RD;                       /* acknowledged */
        cdc_frame();
    }
    if(USB_INTS & USB_INT_BUFF_STATUS)
    {
        const uint32_t done = USB_BUFF_STATUS;  /* read after the SETUP, which cleared endpoint 0's */
        SOC_CLR(SOC_USB_REGS_BASE + 0x58) = done;
        trace(0x42000000ul | (done & 0xFFFFFFul));
        if(done & (1ul << 0))
        {
            if(_setAddressPending)
            {
                USB_ADDR_ENDP = _address;
                _setAddressPending = 0;
            }
            cdc_ep0InDone();
        }
        if(done & (1ul << 1))
            cdc_ep0OutDone((const volatile uint8_t *)USB_DPRAM_EP0_BUF,
                           USB_DPRAM_BUF_CTRL(0, false) & USB_BUF_CTRL_LENGTH_MASK);
        if(done & (1ul << (2u * EP_DATA)))
            cdc_txDone();
        if(done & (1ul << (2u * EP_DATA + 1u)))
            cdc_rxDone((const volatile uint8_t *)DPRAM_OUT_BUF,
                       USB_DPRAM_BUF_CTRL(EP_DATA, false) & USB_BUF_CTRL_LENGTH_MASK);
    }
}
