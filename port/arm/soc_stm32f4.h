#ifndef SOC_STM32F4_INCLUDED
#define SOC_STM32F4_INCLUDED
/**
 * @file soc_stm32f4.h
 * STM32F401 (BOARD=blackpill_f401: STM32F401CCU6, one Cortex-M4F r0p1 at 84 MHz, 256 KB
 * flash, 64 KB SRAM) under the Cortex-M port. Only the registers and bits the port and
 * the HAL use; each block with the section of ST's reference manual RM0368 (rev. 5) it
 * comes from, checked against ST's CMSIS device header stm32f401xc.h (Apache-2.0).
 *
 * Clocks (soc_stm32f4.c): HSE 25 MHz crystal -> PLL (M 25, N 336, P 4, Q 7) -> SYSCLK
 * 84 MHz, the 48 MHz the USB needs; AHB 84, APB1 42, APB2 84 MHz. The timers on APB1 run
 * at twice its clock (RM0368 6.2: a prescaler other than 1), so 84 MHz too.
 *
 * Timers: TIM5 (32 bit) runs free at 1 MHz as the time base, its channel 1 compare is the
 * kernel's tick alarm (as TIMER0 on the RP2350); TIM2 (32 bit, 1 MHz) channel 1 is the
 * application timer of hal/arm/board.h; SysTick at the CPU clock the probe timer.
 *
 * PORT_SOC_STM32F4_QEMU (BOARD=netduinoplus2): the same port on QEMU's STM32F405 model,
 * which has the timers without their compare interrupts and no RCC, PWR, GPIO, flash
 * interface, RTC or IWDG: SysTick is the tick there, TIM2's update interrupt the
 * application timer, TIM4's the watchdog (soc_stm32f4.c, hal/arm/board.c).
 */

#define SOC_NAME                "STM32F401"
#define PORT_SOC_CORES          1u
#define PORT_SOC_PRIO_BITS      4u              /* NVIC: 16 levels, steps of 0x10 (PM0214 4.3.7) */

/* Memory map (RM0368 2.3, 3.3) */
#define SOC_FLASH_BASE          0x08000000u
#define SOC_SRAM_BASE           0x20000000u
#define SOC_SYSMEM_BASE         0x1FFF0000u     /* the ROM's boot loader (DFU, USART) */
#define SOC_UID_BASE            0x1FFF7A10u     /* 96 bit unique device id */

#define SOC_TIM2_BASE           0x40000000u
#define SOC_TIM4_BASE           0x40000800u
#define SOC_TIM5_BASE           0x40000C00u
#define SOC_RTC_BASE            0x40002800u
#define SOC_IWDG_BASE           0x40003000u
#define SOC_PWR_BASE            0x40007000u
#define SOC_USART1_BASE         0x40011000u
#define SOC_SYSCFG_BASE         0x40013800u
#define SOC_EXTI_BASE           0x40013C00u
#define SOC_GPIOA_BASE          0x40020000u
#define SOC_GPIO_STRIDE         0x400u          /* GPIOA, B, C, D, E, then H at 0x40021C00 */
#define SOC_RCC_BASE            0x40023800u
#define SOC_FLASHIF_BASE        0x40023C00u
#define SOC_OTGFS_BASE          0x50000000u
#define SOC_DBGMCU_BASE         0xE0042000u

/* Interrupt lines (RM0368 10.2, table 38) */
#define IRQ_RTC_WKUP            3u
#define IRQ_EXTI0               6u
#define IRQ_TIM2                28u
#define IRQ_USART1              37u
#define IRQ_RTC_ALARM           41u
#define IRQ_TIM5                50u
#define IRQ_OTG_FS              67u

#define IRQ_TIM4                30u

#if defined(PORT_SOC_STM32F4_QEMU)
/* QEMU's Netduino Plus 2 (STM32F405): no clock tree in the model; SysTick counts the 168
   MHz the machine gives the CPU, TIM2..5 count 1 GHz before their prescaler (QEMU's
   stm32f405_soc.c, stm32f2xx_timer.c), the USART's divider does nothing. */
# undef SOC_NAME
# define SOC_NAME               "STM32F405 (QEMU)"
# define SOC_HSE_HZ             8000000ul
# define SOC_SYSCLK_HZ          168000000ul
# define SOC_APB1_HZ            42000000ul
# define SOC_APB2_HZ            84000000ul
# define SOC_TIMCLK_HZ          1000000000ul
#else
#define SOC_HSE_HZ              25000000ul
#define SOC_SYSCLK_HZ           84000000ul
#define SOC_APB1_HZ             42000000ul
#define SOC_APB2_HZ             84000000ul
#define SOC_TIMCLK_HZ           84000000ul      /* TIM2..5 on APB1 x2, TIM9..11 on APB2 */
#endif
#define SOC_TIMER_HZ            1000000ul       /* TIM5 and TIM2 count microseconds */
#define SOC_RUNTIME_HZ          SOC_TIMER_HZ

/* RCC (RM0368 6.3) */
#define RCC_CR                  PORT_REG(SOC_RCC_BASE + 0x00)
#define RCC_PLLCFGR             PORT_REG(SOC_RCC_BASE + 0x04)
#define RCC_CFGR                PORT_REG(SOC_RCC_BASE + 0x08)
#define RCC_AHB1RSTR            PORT_REG(SOC_RCC_BASE + 0x10)
#define RCC_AHB2RSTR            PORT_REG(SOC_RCC_BASE + 0x14)
#define RCC_APB1RSTR            PORT_REG(SOC_RCC_BASE + 0x20)
#define RCC_APB2RSTR            PORT_REG(SOC_RCC_BASE + 0x24)
#define RCC_AHB1ENR             PORT_REG(SOC_RCC_BASE + 0x30)
#define RCC_AHB2ENR             PORT_REG(SOC_RCC_BASE + 0x34)
#define RCC_APB1ENR             PORT_REG(SOC_RCC_BASE + 0x40)
#define RCC_APB2ENR             PORT_REG(SOC_RCC_BASE + 0x44)
#define RCC_BDCR                PORT_REG(SOC_RCC_BASE + 0x70)
#define RCC_CSR                 PORT_REG(SOC_RCC_BASE + 0x74)
#define RCC_CR_HSION            (1ul << 0)
#define RCC_CR_HSIRDY           (1ul << 1)
#define RCC_CR_HSEON            (1ul << 16)
#define RCC_CR_HSERDY           (1ul << 17)
#define RCC_CR_PLLON            (1ul << 24)
#define RCC_CR_PLLRDY           (1ul << 25)
#define RCC_PLLCFGR_M(m)        ((uint32_t)(m) << 0)
#define RCC_PLLCFGR_N(n)        ((uint32_t)(n) << 6)
#define RCC_PLLCFGR_P(p)        ((uint32_t)((p) / 2u - 1u) << 16)   /* 2, 4, 6, 8 */
#define RCC_PLLCFGR_SRC_HSE     (1ul << 22)
#define RCC_PLLCFGR_Q(q)        ((uint32_t)(q) << 24)
#define RCC_CFGR_SW_HSI         (0ul << 0)
#define RCC_CFGR_SW_PLL         (2ul << 0)
#define RCC_CFGR_SW_MASK        (3ul << 0)
#define RCC_CFGR_SWS_MASK       (3ul << 2)
#define RCC_CFGR_SWS_PLL        (2ul << 2)
#define RCC_CFGR_PPRE1_DIV2     (4ul << 10)
#define RCC_AHB1_GPIOA          (1ul << 0)
#define RCC_AHB1_GPIOB          (1ul << 1)
#define RCC_AHB1_GPIOC          (1ul << 2)
#define RCC_AHB2_OTGFS          (1ul << 7)
#define RCC_APB1_TIM2           (1ul << 0)
#define RCC_APB1_TIM5           (1ul << 3)
#define RCC_APB1_PWR            (1ul << 28)
#define RCC_APB2_USART1         (1ul << 4)
#define RCC_APB2_SYSCFG         (1ul << 14)
#define RCC_CSR_LSION           (1ul << 0)
#define RCC_CSR_LSIRDY          (1ul << 1)
#define RCC_CSR_RMVF            (1ul << 24)
#define RCC_CSR_BORRSTF         (1ul << 25)
#define RCC_CSR_PINRSTF         (1ul << 26)
#define RCC_CSR_PORRSTF         (1ul << 27)
#define RCC_CSR_SFTRSTF         (1ul << 28)
#define RCC_CSR_IWDGRSTF        (1ul << 29)
#define RCC_CSR_WWDGRSTF        (1ul << 30)
#define RCC_CSR_LPWRRSTF        (1ul << 31)

/* Flash interface (RM0368 3.8) */
#define FLASH_ACR               PORT_REG(SOC_FLASHIF_BASE + 0x00)
#define FLASH_KEYR              PORT_REG(SOC_FLASHIF_BASE + 0x04)
#define FLASH_SR                PORT_REG(SOC_FLASHIF_BASE + 0x0C)
#define FLASH_CR                PORT_REG(SOC_FLASHIF_BASE + 0x10)
#define FLASH_ACR_LATENCY(ws)   ((uint32_t)(ws) << 0)
#define FLASH_ACR_LATENCY_MASK  (0xFul << 0)
#define FLASH_ACR_PRFTEN        (1ul << 8)
#define FLASH_ACR_ICEN          (1ul << 9)
#define FLASH_ACR_DCEN          (1ul << 10)
#define FLASH_ACR_DCRST         (1ul << 12)
#define FLASH_KEY1              0x45670123ul
#define FLASH_KEY2              0xCDEF89ABul
#define FLASH_SR_EOP            (1ul << 0)
#define FLASH_SR_ERRORS         (0xF2ul)       /* OPERR, WRPERR, PGAERR, PGPERR, PGSERR */
#define FLASH_SR_BSY            (1ul << 16)
#define FLASH_CR_PG             (1ul << 0)
#define FLASH_CR_SER            (1ul << 1)
#define FLASH_CR_SNB(n)         ((uint32_t)(n) << 3)
#define FLASH_CR_PSIZE_X32      (2ul << 8)     /* 32 bit parallelism: 2.7 to 3.6 V */
#define FLASH_CR_STRT           (1ul << 16)
#define FLASH_CR_LOCK           (1ul << 31)

/* PWR (RM0368 5.4): the regulator in Stop, Standby, the backup domain's write access. */
#define PWR_CR                  PORT_REG(SOC_PWR_BASE + 0x00)
#define PWR_CSR                 PORT_REG(SOC_PWR_BASE + 0x04)
#define PWR_CR_LPDS             (1ul << 0)     /* the low power regulator in Stop */
#define PWR_CR_PDDS             (1ul << 1)     /* deep sleep is Standby, not Stop */
#define PWR_CR_CWUF             (1ul << 2)
#define PWR_CR_CSBF             (1ul << 3)
#define PWR_CR_DBP              (1ul << 8)     /* the backup domain (RTC, BDCR) writable */
#define PWR_CSR_WUF             (1ul << 0)
#define PWR_CSR_SBF             (1ul << 1)     /* the reset came out of Standby */

/* The backup domain control (RM0368 6.3.20) and the RTC (RM0368 17.6). */
#define RCC_BDCR_LSEON          (1ul << 0)
#define RCC_BDCR_LSERDY         (1ul << 1)
#define RCC_BDCR_RTCSEL_MASK    (3ul << 8)
#define RCC_BDCR_RTCSEL_LSE     (1ul << 8)
#define RCC_BDCR_RTCSEL_LSI     (2ul << 8)
#define RCC_BDCR_RTCEN          (1ul << 15)
#define RCC_BDCR_BDRST          (1ul << 16)
#define RTC_TR                  PORT_REG(SOC_RTC_BASE + 0x00)
#define RTC_DR                  PORT_REG(SOC_RTC_BASE + 0x04)
#define RTC_CR                  PORT_REG(SOC_RTC_BASE + 0x08)
#define RTC_ISR                 PORT_REG(SOC_RTC_BASE + 0x0C)
#define RTC_PRER                PORT_REG(SOC_RTC_BASE + 0x10)
#define RTC_WUTR                PORT_REG(SOC_RTC_BASE + 0x14)
#define RTC_ALRMAR              PORT_REG(SOC_RTC_BASE + 0x1C)
#define RTC_ALRMASSR            PORT_REG(SOC_RTC_BASE + 0x44)
#define RTC_WPR                 PORT_REG(SOC_RTC_BASE + 0x24)
#define RTC_SSR                 PORT_REG(SOC_RTC_BASE + 0x28)
#define RTC_BKPR(n)             PORT_REG(SOC_RTC_BASE + 0x50 + 4u * (n))
#define RTC_BKP_COUNT           20u            /* 80 bytes */
#define RTC_CR_WUCKSEL_DIV16    (0ul << 0)
#define RTC_CR_WUCKSEL_SPRE     (4ul << 0)     /* the 1 Hz calendar clock */
#define RTC_CR_WUCKSEL_MASK     (7ul << 0)
#define RTC_CR_BYPSHAD          (1ul << 5)     /* the calendar read from the counters, not the shadow registers */
#define RTC_CR_ALRAE            (1ul << 8)
#define RTC_CR_WUTE             (1ul << 10)
#define RTC_CR_ALRAIE           (1ul << 12)
#define RTC_CR_WUTIE            (1ul << 14)
#define RTC_ISR_ALRAWF          (1ul << 0)
#define RTC_ISR_WUTWF           (1ul << 2)
#define RTC_ISR_ALRAF           (1ul << 8)
#define RTC_ISR_INITS           (1ul << 4)
#define RTC_ISR_RSF             (1ul << 5)
#define RTC_ISR_INITF           (1ul << 6)
#define RTC_ISR_INIT            (1ul << 7)
#define RTC_ISR_WUTF            (1ul << 10)
/** A status flag of RTC_ISR cleared without touching INIT (rc_w0 bits beside a rw bit). */
#define RTC_ISR_CLEAR(f)        (RTC_ISR = (~((f) | RTC_ISR_INIT) & 0x1FFFFul) | (RTC_ISR & RTC_ISR_INIT))

/* EXTI (RM0368 10.3): line 22 is the RTC's wake-up timer. */
#define EXTI_IMR                PORT_REG(SOC_EXTI_BASE + 0x00)
#define EXTI_RTSR               PORT_REG(SOC_EXTI_BASE + 0x08)
#define EXTI_PR                 PORT_REG(SOC_EXTI_BASE + 0x14)
#define EXTI_LINE_RTC_WKUP      (1ul << 22)

/* SYSCFG (RM0368 7.2): MEMRMP maps the system memory at 0 for the jump to the loader. */
#define SYSCFG_MEMRMP           PORT_REG(SOC_SYSCFG_BASE + 0x00)

/* GPIO (RM0368 8.4): a port per letter, a pin as port * 16 + bit (gpio_arch.h). */
#define GPIO_BASE(port)         (SOC_GPIOA_BASE + (uint32_t)(port) * SOC_GPIO_STRIDE)
#define GPIO_MODER(port)        PORT_REG(GPIO_BASE(port) + 0x00)
#define GPIO_OTYPER(port)       PORT_REG(GPIO_BASE(port) + 0x04)
#define GPIO_OSPEEDR(port)      PORT_REG(GPIO_BASE(port) + 0x08)
#define GPIO_PUPDR(port)        PORT_REG(GPIO_BASE(port) + 0x0C)
#define GPIO_IDR(port)          PORT_REG(GPIO_BASE(port) + 0x10)
#define GPIO_ODR(port)          PORT_REG(GPIO_BASE(port) + 0x14)
#define GPIO_BSRR(port)         PORT_REG(GPIO_BASE(port) + 0x18)
#define GPIO_AFR(port, hi)      PORT_REG(GPIO_BASE(port) + 0x20 + ((hi) ? 4u : 0u))
#define GPIO_MODE_INPUT         0u
#define GPIO_MODE_OUTPUT        1u
#define GPIO_MODE_AF            2u
#define GPIO_MODE_ANALOG        3u
#define GPIO_PORT_A             0u
#define GPIO_PORT_B             1u
#define GPIO_PORT_C             2u

/* USART (RM0368 19.6) */
#define USART_SR(b)             PORT_REG((b) + 0x00)
#define USART_DR(b)             PORT_REG((b) + 0x04)
#define USART_BRR(b)            PORT_REG((b) + 0x08)
#define USART_CR1(b)            PORT_REG((b) + 0x0C)
#define USART_CR2(b)            PORT_REG((b) + 0x10)
#define USART_CR3(b)            PORT_REG((b) + 0x14)
#define USART_SR_ORE            (1ul << 3)
#define USART_SR_RXNE           (1ul << 5)
#define USART_SR_TC             (1ul << 6)
#define USART_SR_TXE            (1ul << 7)
#define USART_CR1_RE            (1ul << 2)
#define USART_CR1_TE            (1ul << 3)
#define USART_CR1_RXNEIE        (1ul << 5)
#define USART_CR1_UE            (1ul << 13)

/* General purpose timers TIM2..TIM5 (RM0368 13.4) */
#define TIM_CR1(b)              PORT_REG((b) + 0x00)
#define TIM_DIER(b)             PORT_REG((b) + 0x0C)
#define TIM_SR(b)               PORT_REG((b) + 0x10)
#define TIM_EGR(b)              PORT_REG((b) + 0x14)
#define TIM_CCMR1(b)            PORT_REG((b) + 0x18)
#define TIM_CCER(b)             PORT_REG((b) + 0x20)
#define TIM_CNT(b)              PORT_REG((b) + 0x24)
#define TIM_PSC(b)              PORT_REG((b) + 0x28)
#define TIM_ARR(b)              PORT_REG((b) + 0x2C)
#define TIM_CCMR2(b)            PORT_REG((b) + 0x1C)
#define TIM_CCR4(b)             PORT_REG((b) + 0x40)
#define TIM5_OR                 PORT_REG(SOC_TIM5_BASE + 0x50)     /* TI4_RMP: channel 4's input */
#define TIM_SR_CC4IF            (1ul << 4)
#define TIM_CCR1(b)             PORT_REG((b) + 0x34)
#define TIM_CR1_CEN             (1ul << 0)
#define TIM_DIER_UIE            (1ul << 0)
#define TIM_DIER_CC1IE          (1ul << 1)
#define TIM_SR_CC1IF            (1ul << 1)
#define TIM_EGR_UG              (1ul << 0)

/* Independent watchdog (RM0368 17.4): LSI, about 32 kHz (17 to 47 kHz over the range). */
#define IWDG_KR                 PORT_REG(SOC_IWDG_BASE + 0x00)
#define IWDG_PR                 PORT_REG(SOC_IWDG_BASE + 0x04)
#define IWDG_RLR                PORT_REG(SOC_IWDG_BASE + 0x08)
#define IWDG_SR                 PORT_REG(SOC_IWDG_BASE + 0x0C)
#define IWDG_KEY_RELOAD         0xAAAAul
#define IWDG_KEY_UNLOCK         0x5555ul
#define IWDG_KEY_START          0xCCCCul
#define IWDG_LSI_HZ             32000ul

/* Debug MCU (RM0368 23.6): the device id; the freeze bits keep timers and watchdog still
   under a debugger. */
#define DBGMCU_IDCODE           PORT_REG(SOC_DBGMCU_BASE + 0x00)
#define DBGMCU_DEV_ID(v)        ((v) & 0xFFFul)  /* 0x423: STM32F401xB/C */

/** The microsecond time base (TIM5, 32 bit) and its 64 bit form (soc_stm32f4.c extends it;
    interrupts masked by the caller). */
static inline uint32_t soc_nowUs(void)
{
    return TIM_CNT(SOC_TIM5_BASE);
}
uint64_t soc_runTimeCounter(void);

/** Off the USB for UART_CFG_USB_DETACH_MS: D+ (PA12) driven low as an output, an SE0 the
    host takes as the device's removal whatever holds D+ up (the OTG core's pull-up, or a
    resistor on the board, which no disconnect bit and no reset lets go: the host then
    keeps a device that answers no more, the ROM's DFU loader after ":leave" or our
    console after a reset into the loader, measured on the Black Pill 2026-12-11). The
    OTG block is reset first: while its PHY is powered it drives the pins whatever the
    GPIO mode says, and the SE0 would not reach the bus. PA12 is left an output low;
    whoever comes next (hw_init, the ROM after a reset) sets it. TIM5 running, GPIOA
    clocked. */
#ifndef UART_CFG_USB_DETACH_MS
# define UART_CFG_USB_DETACH_MS 150u
#endif
static inline __attribute__((always_inline)) void soc_usbSe0(void)
{
    uint32_t t0;
    RCC_AHB2RSTR |= RCC_AHB2_OTGFS;
    (void)RCC_AHB2RSTR;
    RCC_AHB2RSTR &= ~RCC_AHB2_OTGFS;
    t0 = soc_nowUs();
    GPIO_BSRR(GPIO_PORT_A) = 1ul << (12u + 16u);
    GPIO_MODER(GPIO_PORT_A) = (GPIO_MODER(GPIO_PORT_A) & ~(3ul << 24)) | (GPIO_MODE_OUTPUT << 24);
    while((uint32_t)(soc_nowUs() - t0) < UART_CFG_USB_DETACH_MS * 1000ul)
        ;
}

#if defined(PORT_SOC_STM32F4_QEMU)
/** QEMU: the application timer on the port's SysTick alarm (soc_stm32f4.c): a period in
    microseconds (0 stops it), the time since the last period began, a new period from the
    next one on. Its interrupt is IRQ_TIM2, set pending by the alarm. */
void soc_qemuAppTimer(uint32_t periodUs);
uint32_t soc_qemuAppElapsed(void);
void soc_qemuAppPeriod(uint32_t periodUs);
#endif

/** hal/arm/power_stm32f4.c: the clocks as at boot after a Stop, the time base and the
    tick moved over a Stop (TIM5 stood still), the tick's interrupt off and on around it.
    POWER_RTC_DATA comes back after a Standby in the port's reset cause, before main. */
void rtos_port_clocksRestore(void);
void rtos_port_timeAdvance(uint32_t us);
void rtos_port_tickPause(int paused);

static inline uint8_t soc_coreId(void)
{
    return 0;
}

#endif  /* SOC_STM32F4_INCLUDED */
