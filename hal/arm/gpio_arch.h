#ifndef GPIO_ARCH_INCLUDED
#define GPIO_ARCH_INCLUDED
/**
 * @file gpio_arch.h
 * RP2350 implementation of the GPIO API in hal/gpio.h. A pin is a GPIO number (0..29 on
 * the RP2350A of the Pico 2 W). Output, direction and toggle use the SIO's set/clear/xor
 * registers, atomic in hardware; the pad is taken out of isolation (ISO, set at reset
 * on every pad) and the function select put on SIO.
 */

#include <stdint.h>
#include <stdbool.h>
#include "port_regs.h"

typedef struct gpio_pin
{
    uint8_t num;
} gpio_pin_t;

#define GPIO_PIN(n)  { (n) }

#if defined(PORT_SOC_MPS2)
/* CMSDK GPIO0 of the MPS2 (QEMU leaves it unimplemented: the writes go nowhere, the
   reads give 0; the API is complete so that the applications build). */
static inline void gpio_output(const gpio_pin_t *p)      { CMSDK_GPIO_OUTENSET = 1ul << p->num; }
static inline void gpio_input(const gpio_pin_t *p, bool pullup) { (void)pullup; CMSDK_GPIO_OUTENCLR = 1ul << p->num; }
static inline void gpio_write(const gpio_pin_t *p, bool high)
{
    if(high) CMSDK_GPIO_DATAOUT |= 1ul << p->num; else CMSDK_GPIO_DATAOUT &= ~(1ul << p->num);
}
static inline bool gpio_read(const gpio_pin_t *p)        { return (CMSDK_GPIO_DATA & (1ul << p->num)) != 0; }
static inline void gpio_toggle(const gpio_pin_t *p)      { CMSDK_GPIO_DATAOUT ^= 1ul << p->num; }
#elif defined(PORT_SOC_STM32F4)
/* STM32F4 (RM0368 8.4): a pin is port * 16 + bit (GPIO_PIN_PX(GPIO_PORT_C, 13) = PC13),
   its clock enabled by rtos_port_earlyInit (ports A to C). The output through BSRR, atomic
   in hardware; the mode and pull fields are read-modify-write. */
# define GPIO_PIN_PX(port, bit)  GPIO_PIN((port) * 16u + (bit))
static inline void gpio_stm32Mode(uint8_t num, uint32_t mode, uint32_t pupd)
{
    const uint32_t port = num >> 4, sh = (num & 15u) * 2u;
    GPIO_PUPDR(port) = (GPIO_PUPDR(port) & ~(3ul << sh)) | (pupd << sh);
    GPIO_MODER(port) = (GPIO_MODER(port) & ~(3ul << sh)) | (mode << sh);
}
/** An alternate function (0..15) on a pin, for the HAL's drivers. */
static inline void gpio_stm32Alternate(uint8_t num, uint32_t af, uint32_t pupd)
{
    const uint32_t port = num >> 4, sh = (num & 7u) * 4u;
    GPIO_AFR(port, (num & 8u) != 0) = (GPIO_AFR(port, (num & 8u) != 0) & ~(0xFul << sh)) | (af << sh);
    GPIO_OSPEEDR(port) |= 2ul << ((num & 15u) * 2u);      /* high speed (RM0368 8.4.3) */
    gpio_stm32Mode(num, GPIO_MODE_AF, pupd);
}
static inline void gpio_output(const gpio_pin_t *p)      { gpio_stm32Mode(p->num, GPIO_MODE_OUTPUT, 0u); }
static inline void gpio_input(const gpio_pin_t *p, bool pullup) { gpio_stm32Mode(p->num, GPIO_MODE_INPUT, pullup ? 1u : 0u); }
static inline void gpio_write(const gpio_pin_t *p, bool high)
{
    GPIO_BSRR(p->num >> 4) = 1ul << ((p->num & 15u) + (high ? 0u : 16u));
}
static inline bool gpio_read(const gpio_pin_t *p)        { return (GPIO_IDR(p->num >> 4) & (1ul << (p->num & 15u))) != 0; }
static inline void gpio_toggle(const gpio_pin_t *p)
{
    gpio_write(p, (GPIO_ODR(p->num >> 4) & (1ul << (p->num & 15u))) == 0);
}
#else

static inline void gpio_setFunction(uint8_t num, uint32_t funcsel, uint32_t pad)
{
    PADS_BANK0_GPIO(num) = pad;                 /* without ISO: the pad is live */
    IO_BANK0_GPIO_CTRL(num) = funcsel;
}

static inline void gpio_output(const gpio_pin_t *p)
{
    gpio_setFunction(p->num, IO_FUNCSEL_SIO, PADS_IE | PADS_DRIVE_4MA | PADS_SCHMITT);
    SIO_GPIO_OE_SET = 1ul << p->num;
}

static inline void gpio_input(const gpio_pin_t *p, bool pullup)
{
    SIO_GPIO_OE_CLR = 1ul << p->num;
    gpio_setFunction(p->num, IO_FUNCSEL_SIO, PADS_IE | PADS_SCHMITT | (pullup ? PADS_PUE : 0u));
}

static inline void gpio_write(const gpio_pin_t *p, bool high)
{
    if(high)
        SIO_GPIO_OUT_SET = 1ul << p->num;
    else
        SIO_GPIO_OUT_CLR = 1ul << p->num;
}

static inline bool gpio_read(const gpio_pin_t *p)
{
    return (SIO_GPIO_IN & (1ul << p->num)) != 0;
}

static inline void gpio_toggle(const gpio_pin_t *p)
{
    SIO_GPIO_OUT_XOR = 1ul << p->num;
}
#endif  /* PORT_SOC_MPS2 / STM32F4 / RP2350 */

#endif  /* GPIO_ARCH_INCLUDED */
