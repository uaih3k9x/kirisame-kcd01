/* 时钟、引脚安全状态、毫秒计时、异常处理、V33 监视、显示供电、按键、编码器、灯。
 * 手册页码指 CH32FV2x_V3xRM V2.5；“数据手册”指 CH32V303/305/307/317 V3.9。 */
#include "bsp_private.h"
#include "logic.h"

/* PLL 固定 96 MHz，USB 由 USBPRE 二分频得 48 MHz（RM 3.3.5.6、3.4.2）。
 * HCLK 可再除 2：首板体检用 48 MHz 降低功耗，不影响 USB。 */
#ifndef BSP_HCLK_DIV
#define BSP_HCLK_DIV 1
#endif
#if BSP_HCLK_DIV != 1 && BSP_HCLK_DIV != 2
#error "BSP_HCLK_DIV 只能是 1 或 2"
#endif
#define PLL_HZ 96000000u
#define HSI_HZ 8000000u

#ifndef OPTION_WORD
#define OPTION_WORD ((const volatile uint32_t *)0x1ffff800u)
#endif

enum { PERSIST_MAGIC = 0x4b434442 };
NOINIT volatile bsp_persist_t bsp_persist;
_Static_assert(sizeof(bsp_persist_t) <= 64, "bsp 保留区只有 64 字节");

static bsp_clock_t clock_kind;
static uint32_t hclk = HSI_HZ;
static uint32_t tick_period;          /* 0 表示 SysTick 仍在自由计数 */
static volatile uint32_t millis;
static volatile bool sag_seen;
static disp_fsm_t disp;
static bool after_trap;

/* ---- 引脚 ---- */
void pin_mode(GPIO_TypeDef *port, unsigned n, unsigned cfg) {
    volatile uint32_t *reg = n < 8 ? &port->CFGLR : &port->CFGHR;
    unsigned shift = (n & 7) * 4;
    uint32_t irq = IRQ_SAVE();          /* 中断里也会改引脚，读改写不能被打断 */
    *reg = (*reg & ~(15u << shift)) | (cfg << shift);
    IRQ_RESTORE(irq);
}

/* 停车状态：U4、U5 无电时，除带外部上拉的 CSn（R9）、LOAD（R18）改为输入外，
 * 其余总线输出低电平，不向断电的芯片送高电平。 */
void bsp_panel_pins(bool active) {
    GPIOA->BCR = 1u << 5 | 1u << 6 | 1u << 7;
    GPIOB->BCR = 1u << 0 | 1u << 13 | 1u << 15;
    if (active) {
        pin_set(GPIOA, 4, true);
        pin_set(GPIOB, 12, true);
    }
    pin_mode(GPIOA, 4, active ? PIN_OUT_FAST : PIN_FLOAT);
    pin_mode(GPIOB, 12, active ? PIN_OUT_FAST : PIN_FLOAT);
    pin_mode(GPIOA, 6, PIN_OUT_FAST);
    pin_mode(GPIOB, 0, PIN_OUT);
    pin_mode(GPIOA, 5, active ? PIN_AF : PIN_OUT);
    pin_mode(GPIOA, 7, active ? PIN_AF : PIN_OUT);
    pin_mode(GPIOB, 13, active ? PIN_AF : PIN_OUT);
    pin_mode(GPIOB, 15, active ? PIN_AF : PIN_OUT);
}

static void pins_init(void) {
    RCC->APB2PCENR |= RCC_AFIOEN | RCC_IOPAEN | RCC_IOPBEN | RCC_IOPCEN;
    (void)RCC->APB2PCENR;
    /* 先写输出值再改方向，避免毛刺。PA8、PB1 复位时由 R31、R5 下拉。 */
    GPIOA->BCR = 1u << 8 | 1u << 9 | 1u << 10;
    GPIOB->BCR = 1u << 1 | 1u << 10 | 1u << 11;
    pin_mode(GPIOA, 8, PIN_OUT);
    pin_mode(GPIOB, 1, PIN_OUT);
    pin_mode(GPIOB, 10, PIN_OUT);
    pin_mode(GPIOB, 11, PIN_OUT);
    /* PA9/PA10 复用为 OTG VBUS/ID，但 OTG_CR.OTG_EN 复位为 0（RM 23.2.1.8），
     * 固件不置位，因此可作普通输出；沁恒 USBFS CDC 示例同样用 PA9 作串口。 */
    pin_mode(GPIOA, 9, PIN_OUT);
    pin_mode(GPIOA, 10, PIN_OUT);
    bsp_panel_pins(false);
    /* 按键、编码器有外部 10k 上拉；再开内部上拉，未装件时也不会悬空误报。
     * PA13/PA14 不碰，也不写 AFIO_PCFR1，SDI 始终可用（RM SW_CFG 复位值 000）。 */
    GPIOA->BSHR = 1u << 0 | 1u << 1 | 1u << 15;
    GPIOB->BSHR = 1u << 3 | 1u << 4 | 1u << 5 | 1u << 8 | 1u << 9;
    pin_mode(GPIOA, 0, PIN_PULL);
    pin_mode(GPIOA, 1, PIN_PULL);
    pin_mode(GPIOA, 15, PIN_PULL);
    for (unsigned i = 3; i <= 9; i++) if (i != 6 && i != 7) pin_mode(GPIOB, i, PIN_PULL);
    GPIOB->BCR = 1u << 2 | 1u << 6 | 1u << 7 | 1u << 14;
    pin_mode(GPIOB, 2, PIN_PULL);
    pin_mode(GPIOB, 6, PIN_PULL);
    pin_mode(GPIOB, 7, PIN_PULL);
    pin_mode(GPIOB, 14, PIN_PULL);
    /* J1 串口暂不使用，下拉可避免向未上电的对端送电。 */
    GPIOA->BCR = 1u << 2 | 1u << 3;
    pin_mode(GPIOA, 2, PIN_PULL);
    pin_mode(GPIOA, 3, PIN_PULL);
    GPIOC->BCR = 0x7f;
    for (unsigned i = 0; i < 7; i++) pin_mode(GPIOC, i, PIN_PULL);
}

/* ---- 计时 ---- */
static uint32_t elapsed_ticks(uint32_t *last) {
    uint32_t now = (uint32_t)SysTick->CNT;
    uint32_t d = now >= *last ? now - *last : now + tick_period - *last;
    *last = now;
    return d;
}

bool bsp_wait(volatile uint32_t *reg, uint32_t mask, uint32_t value, uint32_t ms) {
    uint32_t limit = ms * (hclk / 1000), spent = 0, last = (uint32_t)SysTick->CNT;
    while ((*reg & mask) != value) {
        spent += elapsed_ticks(&last);
        if (spent > limit) return (*reg & mask) == value;
    }
    return true;
}

bool bsp_wait16(volatile uint16_t *reg, uint16_t mask, uint16_t value, uint32_t ms) {
    uint32_t limit = ms * (hclk / 1000), spent = 0, last = (uint32_t)SysTick->CNT;
    while ((*reg & mask) != value) {
        spent += elapsed_ticks(&last);
        if (spent > limit) return (*reg & mask) == value;
    }
    return true;
}

static void spin_ms(uint32_t ms) {
    uint32_t left = ms * (hclk / 1000), last = (uint32_t)SysTick->CNT;
    for (;;) {
        uint32_t d = elapsed_ticks(&last);
        if (d >= left) return;
        left -= d;
    }
}

void __attribute__((interrupt)) bsp_systick(void) {
    SysTick->SR = 0;
    millis++;
}

uint32_t bsp_millis(void) { return millis; }
uint32_t bsp_hclk_hz(void) { return hclk; }
bsp_clock_t bsp_clock(void) { return clock_kind; }

void bsp_delay_ms(uint32_t ms) {
    uint32_t t0 = millis;
    while (millis - t0 < ms) {
        bsp_disp_poll();
        bsp_sdi_poll();
    }
}

void bsp_irq_enable(unsigned irq) { PFIC->IENR[irq / 32] = 1u << (irq % 32); }
void bsp_irq_disable(unsigned irq) {
    PFIC->IRER[irq / 32] = 1u << (irq % 32);
    FENCE();
}

/* ---- 时钟 ---- */
static bool pll_start(bool hse) {
    RCC->CTLR &= ~RCC_PLLON;
    if (!bsp_wait(&RCC->CTLR, RCC_PLLRDY, 0, 10)) return false;
    /* HSI 不分频送 PLL：EXTEN_CTR.HSIPRE（RM 31 章；EVT SetSysClockTo96_HSI）。 */
    if (hse) EXTEN->EXTEN_CTR &= ~EXTEN_PLL_HSI_PRE;
    else EXTEN->EXTEN_CTR |= EXTEN_PLL_HSI_PRE;
    RCC->CFGR2 = 0;     /* PREDIV1 不分频；USBFSSRC = PLLCLK */
    /* D8C 系列 PLLMUL 编码与 D8 不同，12 倍频用 *_EXTEN。PCLK1 <= 48 MHz。 */
    RCC->CFGR0 = RCC_PLLMULL12_EXTEN | RCC_USBPRE | RCC_ADCPRE_DIV8 |
                 (hse ? RCC_PLLSRC : 0) |
                 (BSP_HCLK_DIV == 2 ? RCC_HPRE_DIV2 : RCC_PPRE1_DIV2);
    RCC->CTLR |= RCC_PLLON;
    return bsp_wait(&RCC->CTLR, RCC_PLLRDY, RCC_PLLRDY, 10);
}

static void clock_init(void) {
    bool hse = !bsp_persist.force_hsi;
    bsp_persist.force_hsi = 0;
    /* SysTick 以 HSI 8 MHz 自由计数，作为下面所有等待的时基。 */
    SysTick->CTLR = 0;
    SysTick->CNT = 0;
    SysTick->CMP = ~0ull;
    SysTick->CTLR = 5;                  /* STE | STCLK，RM 9.5.5.1 */
    if (hse) {
        /* 数据手册 4.3.5：8 MHz 晶体典型 1.5 ms，最大 4 ms；放宽到 100 ms。 */
        RCC->CTLR |= RCC_HSEON;
        hse = bsp_wait(&RCC->CTLR, RCC_HSERDY, RCC_HSERDY, 100) && pll_start(true);
    }
    if (!hse) RCC->CTLR &= ~RCC_HSEON;
    if (!hse && !pll_start(false)) {
        RCC->CTLR &= ~RCC_PLLON;
        RCC->CFGR0 = 0;
        clock_kind = BSP_CLK_HSI_RAW;
        return;
    }
    RCC->CFGR0 |= RCC_SW_PLL;
    if (!bsp_wait(&RCC->CFGR0, RCC_SWS, RCC_SWS_PLL, 10)) {
        RCC->CFGR0 = 0;
        clock_kind = BSP_CLK_HSI_RAW;
        return;
    }
    hclk = PLL_HZ / BSP_HCLK_DIV;
    clock_kind = hse ? BSP_CLK_HSE : BSP_CLK_HSI;
    if (hse) RCC->CTLR |= RCC_CSSON;    /* 之后晶振停振进 NMI */
}

static void systick_init(void) {
    SysTick->CTLR = 0;
    SysTick->SR = 0;
    SysTick->CNT = 0;
    tick_period = hclk / 1000;
    SysTick->CMP = tick_period - 1;
    SysTick->CTLR = 0xf;                /* STE | STIE | STCLK | STRE */
    bsp_irq_enable(SysTick_IRQn);
}

/* ---- 异常 ---- */
void bsp_panel_kill(void) {
    pin_set(GPIOB, 1, false);           /* PB1 收回普通输出，不等 PWM 更新 */
    pin_mode(GPIOB, 1, PIN_OUT);
    GPIOA->BCR = 1u << 8;
    bsp_panel_pins(false);
}

static void sys_reset(void) {
    NVIC_SystemReset();
    for (;;) bsp_wdg_feed();            /* 等复位生效 */
}

/* 终点：不返回，也不复位。看门狗可能已经启动且无法停止，所以在这里喂。
 * 异常现场留在 bsp_persist，LinkE 从 0x20000000 读。 */
static void __attribute__((noreturn)) halt(void) {
    (void)IRQ_SAVE();
    bsp_wdg_feed();
    bsp_panel_kill();
    bsp_lamp(BSP_LAMP_CUE, false);
    bsp_lamp(BSP_LAMP_PLAY, false);
    bsp_lamp(BSP_LAMP_B, false);
    bsp_persist.trapped = 0;            /* 之后的软件复位只可能来自 LinkE，应重新计数 */
    tick_period = 0;                    /* SysTick 改为自由计数，此时可能还没初始化 */
    SysTick->CTLR = 0;
    SysTick->CMP = ~0ull;
    SysTick->CTLR = 5;
    for (bool on = true;; on = !on) {   /* A 灯亮 0.1 秒、灭 0.1 秒 */
        bsp_lamp(BSP_LAMP_A, on);
        spin_ms(100);
        bsp_wdg_feed();
    }
}

void __attribute__((interrupt)) bsp_nmi(void) {
    /* CSS 已自动切回 HSI。外设分频全乱了，最简单可靠的办法是复位后改用 HSI。 */
    bsp_panel_kill();
    RCC->INTR |= RCC_CSSC;
    bsp_persist.force_hsi = 1;
    sys_reset();
}

void __attribute__((interrupt)) bsp_trap(void) {
    uint32_t cause = CSR_READ("mcause"), pc = CSR_READ("mepc"), value = CSR_READ("mtval");
    bsp_panel_kill();
    bsp_persist.trap_cause = cause;
    bsp_persist.trap_pc = pc;
    bsp_persist.trap_value = value;
    bsp_persist.trapped = 1;
    if (++bsp_persist.traps >= TRAP_LIMIT) halt();
    sys_reset();
}

/* ---- V33 监视 ---- */
bool bsp_v33_low(void) { return PWR->CSR & PWR_CSR_PVDO; }

void __attribute__((interrupt)) bsp_pvd(void) {
    EXTI->INTFR = 1u << 16;
    if (bsp_v33_low()) {
        bsp_panel_kill();
        sag_seen = true;
    }
}

static void pvd_init(void) {
    RCC->APB1PCENR |= RCC_PWREN;
    /* PLS=101：下降沿 2.96 V，上升沿 3.05 V（数据手册表 4-4-1）。头文件里的
     * PLS_2V7 名称是旧标注，以表为准。110、111 档离 3.3 V LDO 下限太近，易误报。 */
    PWR->CTLR = (PWR->CTLR & ~(uint32_t)PWR_CTLR_PLS) | PWR_CTLR_PLS_MODE5 | PWR_CTLR_PVDE;
    spin_ms(1);
    EXTI->RTENR |= 1u << 16;
    EXTI->FTENR |= 1u << 16;
    EXTI->INTFR = 1u << 16;
    EXTI->INTENR |= 1u << 16;
    bsp_irq_enable(PVD_IRQn);
}

static void adc_init(void) {
    RCC->APB2PCENR |= RCC_ADC1EN;
    ADC1->SAMPTR1 = 7u << 21;           /* 通道 17：239.5 周期 */
    ADC1->RSQR1 = 0;
    ADC1->RSQR3 = 17;
    ADC1->CTLR2 = ADC_TSVREFE | ADC_EXTSEL | ADC_EXTTRIG | ADC_ADON;
    spin_ms(1);
    ADC1->CTLR2 |= ADC_RSTCAL;
    if (!bsp_wait(&ADC1->CTLR2, ADC_RSTCAL, 0, 5)) return;
    ADC1->CTLR2 |= ADC_CAL;
    bsp_wait(&ADC1->CTLR2, ADC_CAL, 0, 5);
}

uint32_t bsp_vdd_mv(void) {
    uint32_t sum = 0;
    for (unsigned i = 0; i < 8; i++) {
        ADC1->STATR = 0;
        ADC1->CTLR2 |= ADC_SWSTART;
        if (!bsp_wait(&ADC1->STATR, ADC_EOC, ADC_EOC, 2)) return 0;
        sum += ADC1->RDATAR & 0xfff;
    }
    /* VREFINT 典型 1.20 V，范围 1.17..1.23 V（数据手册表 4-5），误差约 2.5%。 */
    return sum ? 1200u * 4096u * 8u / sum : 0;
}

/* ---- 显示供电与背光 ---- */
static void apply(bsp_disp_t before) {
    if (disp.state == before) return;
    if (disp.state != BSP_DISP_RAMP) bsp_persist.ramp = 0;
    if (disp.state == BSP_DISP_ON) {
        bsp_panel_pins(true);
        if (sag_seen) bsp_panel_kill();
    } else if (disp.state != BSP_DISP_RAMP) {
        bsp_panel_kill();
    }
}

bool bsp_disp_power(bool on) {
    bsp_disp_t before = disp.state;
    sag_seen = false;
    bool ok = disp_fsm_request(&disp, on, bsp_v33_low(), millis);
    if (before == BSP_DISP_OFF && disp.state == BSP_DISP_RAMP) {
        bsp_persist.ramp = RAMP_MARK;   /* 必须先于 PA8：短路可能让 MCU 立即复位 */
        FENCE();
        pin_set(GPIOA, 8, true);
        if (sag_seen) bsp_panel_kill(); /* 中断恰好在置高之前到来 */
    }
    apply(before);
    return ok;
}

bsp_disp_t bsp_disp_poll(void) {
    if (bsp_persist.traps && millis >= TRAP_FORGIVE_MS) bsp_persist.traps = 0;
    bsp_disp_t before = disp.state;
    bool sag = sag_seen || bsp_v33_low();
    sag_seen = false;
    disp_fsm_tick(&disp, sag, millis);
    apply(before);
    return disp.state;
}

bsp_lock_t bsp_disp_lock(void) { return disp.lock; }

void bsp_backlight(uint8_t level) {
    if (disp.state != BSP_DISP_ON) level = 0;
    TIM3->CH4CVR = level;
    pin_mode(GPIOB, 1, level ? PIN_AF : PIN_OUT);
    if (sag_seen) bsp_panel_kill();
}

/* ---- 定时器：TIM2 编码器，TIM3_CH4 背光 ---- */
static void timers_init(void) {
    RCC->APB1PCENR |= RCC_TIM2EN | RCC_TIM3EN;
    TIM2->PSC = 0;
    TIM2->ATRLR = 0xffff;
    TIM2->CHCTLR1 = 0xf1f1;             /* CC1S=CC2S=01，输入滤波最大 */
    TIM2->CCER = 0;
    TIM2->SMCFGR = 3;                   /* 编码器模式 3，两相四倍频 */
    TIM2->CNT = 0;
    TIM2->CTLR1 = 0x0200 | 1;           /* CKD=4 分频，配合滤波；使能 */

    TIM3->PSC = (uint16_t)(hclk / (255u * 1000u) - 1);   /* 约 1 kHz */
    TIM3->ATRLR = 254;
    TIM3->CHCTLR2 = 0x6800;             /* 通道 4 PWM 模式 1，预装载 */
    TIM3->CH4CVR = 0;
    TIM3->CCER = 1u << 12;
    TIM3->SWEVGR = 1;
    TIM3->CTLR1 = 0x81;
}

uint16_t bsp_encoder(void) { return (uint16_t)TIM2->CNT; }

/* ---- 按键与灯 ---- */
uint8_t bsp_keys_raw(void) {
    uint32_t a = ~GPIOA->INDR, b = ~GPIOB->INDR;
    return (uint8_t)((b >> 9 & 1) << 0 | (b >> 8 & 1) << 1 | (b >> 5 & 1) << 2 |
                     (b >> 4 & 1) << 3 | (b >> 3 & 1) << 4 | (a >> 15 & 1) << 5);
}

void bsp_lamp(bsp_lamp_t lamp, bool on) {
    switch (lamp) {
    case BSP_LAMP_CUE:  pin_set(GPIOB, 10, on); break;
    case BSP_LAMP_PLAY: pin_set(GPIOB, 11, on); break;
    case BSP_LAMP_A:    pin_set(GPIOA, 9, on); break;
    case BSP_LAMP_B:    pin_set(GPIOA, 10, on); break;
    case BSP_LAMP_COUNT: break;
    }
}

/* ---- 独立看门狗 ---- */
void bsp_wdg_start(uint32_t ms) {
    /* LSI 典型 39 kHz，范围 25..60（数据手册表 4-15）；256 分频，每格约 6.6 ms。 */
    uint32_t n = ms * 39u / 256u;
    if (n < 1) n = 1;
    if (n > 0xfff) n = 0xfff;
    /* 内核被调试器暂停时停表：CSR 0x7C0 的 IWDG_STOP 位（EVT ch32v30x_dbgmcu）。 */
    CSR_SET("0x7c0", 0x100);
    IWDG->CTLR = 0xcccc;                /* 启动，同时打开 LSI */
    IWDG->CTLR = 0x5555;                /* 解锁 PSCR、RLDR */
    IWDG->PSCR = 6;
    IWDG->RLDR = n;
    bsp_wait(&IWDG->STATR, 3, 0, 50);   /* 等新值同步到 LSI 时钟域 */
    IWDG->CTLR = 0xaaaa;
}

void bsp_wdg_feed(void) { IWDG->CTLR = 0xaaaa; }

/* ---- 启动 ---- */
bsp_info_t bsp_info(void) {
    /* 只读选择字 USER 字节：0x1FFFF800 的 [23:16]（RM 表 32-4）。 */
    uint32_t word = *OPTION_WORD;
    return (bsp_info_t){ bsp_persist.boots, bsp_persist.reset_flags, bsp_persist.traps,
                         (uint8_t)(word >> 21 & 7), after_trap };
}

void bsp_init(void) {
    pins_init();
    if (bsp_persist.magic != PERSIST_MAGIC) {
        volatile uint32_t *p = (volatile uint32_t *)&bsp_persist;
        for (unsigned i = 0; i < sizeof bsp_persist / 4; i++) p[i] = 0;
        bsp_persist.magic = PERSIST_MAGIC;
    }
    bsp_persist.boots++;
    bsp_persist.reset_flags = RCC->RSTSCKR & 0xfe000000u;
    RCC->RSTSCKR |= RCC_RMVF;
    after_trap = bsp_persist.trapped != 0;
    bsp_persist.traps = traps_at_boot(bsp_persist.traps, after_trap || bsp_persist.force_hsi,
                                      bsp_persist.reset_flags);
    bsp_persist.trapped = 0;
    if (bsp_persist.traps >= TRAP_LIMIT) halt();
    /* 上次死在显示上电途中，本次启动不再开。标记随即清掉，人工复位后可以再试。 */
    disp_fsm_init(&disp, bsp_persist.ramp == RAMP_MARK);
    bsp_persist.ramp = 0;

    clock_init();
    systick_init();
    pvd_init();
    adc_init();
    timers_init();
}
