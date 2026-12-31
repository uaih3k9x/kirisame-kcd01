/* 用假寄存器跑 bsp_core.c：反复异常后的停机、看门狗、计数清零、显示断电顺序。
 * 每次访问外设宏都会推进假硬件，所以能按先后顺序观察引脚。 */
#include "check.h"
#include <setjmp.h>
#include <stdint.h>
#include <string.h>
#define KCD_FAKE_CPU
#define IRQ_SAVE()       0u
#define IRQ_RESTORE(s)   ((void)(s))
#define CSR_READ(name)   ((uint32_t)sizeof(name))     /* mcause 7，mepc、mtval 5 或 6 */
#define CSR_SET(name, v) ((void)(v))
#define NOINIT
#define FENCE()          ((void)0)
/* 外设结构体用沁恒原头文件；core_riscv.h 含 RISC-V 汇编，主机编不了，只补用到的部分。 */
#include <stdbool.h>
#define __CORE_RISCV_H__
#define __I volatile const
#define __O volatile
#define __IO volatile
typedef enum { DISABLE = 0, ENABLE = !DISABLE } FunctionalState;
typedef enum { RESET = 0, SET = !RESET } FlagStatus, ITStatus;
typedef struct { volatile uint32_t CTLR, SR; volatile uint64_t CNT, CMP; } SysTick_Type;
typedef struct { volatile uint32_t IENR[8], IRER[8]; } PFIC_Type;
#include "ch32v30x.h"
#undef GPIOA
#undef GPIOB
#undef GPIOC
#undef RCC
#undef EXTEN
#undef PWR
#undef EXTI
#undef ADC1
#undef TIM2
#undef TIM3
#undef IWDG
#undef SysTick
#undef PFIC
static struct {
    GPIO_TypeDef a, b, c;
    RCC_TypeDef rcc;
    EXTEN_TypeDef exten;
    PWR_TypeDef pwr;
    EXTI_TypeDef exti;
    ADC_TypeDef adc;
    TIM_TypeDef tim2, tim3;
    IWDG_TypeDef iwdg;
    SysTick_Type tick;
    PFIC_Type pfic;
} hw;
static jmp_buf on_reset, on_stop;
static uint32_t feeds, stop_after_feeds, a_toggles;
static bool wdg_on, crystal = true;
static uint32_t order, bl_off_at, power_off_at;
static void hw_sync(void);
#define HW(x) (*(hw_sync(), &hw.x))
#define GPIOA (&HW(a))
#define GPIOB (&HW(b))
#define GPIOC (&HW(c))
#define RCC (&HW(rcc))
#define EXTEN (&HW(exten))
#define PWR (&HW(pwr))
#define EXTI (&HW(exti))
#define ADC1 (&HW(adc))
#define TIM2 (&HW(tim2))
#define TIM3 (&HW(tim3))
#define IWDG (&HW(iwdg))
#define SysTick (&HW(tick))
#define PFIC (&HW(pfic))
static const uint32_t option_word = 0x00ff5aa5;
#define OPTION_WORD (&option_word)
#define NVIC_SystemReset() longjmp(on_reset, 1)
#define interrupt used
void bsp_sdi_poll(void) {}
#include "../bsp/bsp_core.c"
#undef interrupt

static void latch(GPIO_TypeDef *g) {
    g->OUTDR = (g->OUTDR | (g->BSHR & 0xffff)) & ~(g->BSHR >> 16) & ~g->BCR;
    g->BSHR = 0;
    g->BCR = 0;
}
static unsigned cfg(const GPIO_TypeDef *g, unsigned n) {
    return (n < 8 ? g->CFGLR : g->CFGHR) >> (n & 7) * 4 & 15;
}
static bool lit(void) {
    latch(&hw.b);
    return cfg(&hw.b, 1) == PIN_AF || (hw.b.OUTDR & 2);
}
static bool powered(void) {
    latch(&hw.a);
    return hw.a.OUTDR & 1u << 8;
}

static void hw_sync(void) {
    static bool was_lit, was_on, was_a;
    latch(&hw.a);
    latch(&hw.b);
    latch(&hw.c);
    order++;
    if (was_lit && !lit()) bl_off_at = order;
    if (was_on && !powered()) power_off_at = order;
    if (was_a != !!(hw.a.OUTDR & 1u << 9)) a_toggles++;
    was_lit = lit();
    was_on = powered();
    was_a = hw.a.OUTDR & 1u << 9;
    hw.tick.CNT += 500;
    if (hw.tick.CTLR & 8 && hw.tick.CNT > hw.tick.CMP) hw.tick.CNT = 0;
    if (hw.rcc.CTLR & RCC_HSEON && crystal) hw.rcc.CTLR |= RCC_HSERDY;
    if (hw.rcc.CTLR & RCC_PLLON) hw.rcc.CTLR |= RCC_PLLRDY;
    else hw.rcc.CTLR &= ~RCC_PLLRDY;
    if (hw.rcc.CFGR0 & RCC_SW_PLL) hw.rcc.CFGR0 |= RCC_SWS_PLL;
    hw.adc.CTLR2 &= ~(uint32_t)(ADC_RSTCAL | ADC_CAL);
    if (hw.iwdg.CTLR == 0xcccc) wdg_on = true;
    if (hw.iwdg.CTLR == 0xaaaa) {
        hw.iwdg.CTLR = 0;
        feeds++;
        if (stop_after_feeds && feeds >= stop_after_feeds) longjmp(on_stop, 1);
    }
}

enum { POR = 0x0c000000, PIN = 0x04000000, SFT = 0x14000000, DOG = 0x24000000 };
static void chip_reset(uint32_t flags) {    /* RAM 保留；外设和 .bss 回到初值 */
    memset(&hw, 0, sizeof hw);
    hw.rcc.RSTSCKR = flags;
    clock_kind = BSP_CLK_HSE;
    hclk = HSI_HZ;
    tick_period = 0;
    millis = 0;
    sag_seen = false;
    memset(&disp, 0, sizeof disp);
    after_trap = false;
    wdg_on = false;
    feeds = a_toggles = bl_off_at = power_off_at = 0;
}
static bool boot(uint32_t flags) {          /* 返回 false 表示直接停机 */
    chip_reset(flags);
    stop_after_feeds = 50;
    if (setjmp(on_stop)) return false;
    bsp_init();
    stop_after_feeds = 0;
    return true;
}
static void display_on(void) {
    CHECK(bsp_disp_power(true));
    millis += 100;
    CHECK(bsp_disp_poll() == BSP_DISP_ON);
    bsp_backlight(200);
    CHECK(lit() && cfg(&hw.a, 5) == PIN_AF);
}
static bool trap(void) {                    /* 返回 true 表示复位，false 表示停机 */
    stop_after_feeds = feeds + 50;
    if (setjmp(on_stop)) return false;
    if (setjmp(on_reset)) return true;
    bsp_trap();
    return false;
}
static void check_dark(void) {
    hw_sync();
    CHECK(!powered() && !lit());
    CHECK(cfg(&hw.a, 8) == PIN_OUT && cfg(&hw.b, 1) == PIN_OUT);
    CHECK(cfg(&hw.a, 5) == PIN_OUT && cfg(&hw.a, 7) == PIN_OUT && !(hw.a.OUTDR & 0xe0));
    CHECK(cfg(&hw.b, 13) == PIN_OUT && cfg(&hw.b, 15) == PIN_OUT && !(hw.b.OUTDR & 0xa001));
    CHECK(cfg(&hw.a, 4) == PIN_FLOAT && cfg(&hw.b, 12) == PIN_FLOAT);
}

static void three_traps_really_stop(void) {
    bsp_persist.magic = 0;
    CHECK(boot(POR) && bsp_clock() == BSP_CLK_HSE);
    CHECK(trap() && boot(SFT) && bsp_info().traps == 1 && bsp_info().after_trap);
    CHECK(trap() && boot(SFT) && bsp_info().traps == 2);
    bsp_wdg_start(2000);
    display_on();
    CHECK(wdg_on);
    CHECK(!trap());                         /* 第三次：停住，不复位 */
    check_dark();
    CHECK(bl_off_at && bl_off_at < power_off_at);
    CHECK(feeds >= 50 && a_toggles >= 40);  /* 一直在喂狗、闪灯 */
    CHECK(bsp_persist.traps == 3 && bsp_persist.trap_cause == 7);

    CHECK(!boot(DOG));                      /* 万一仍被看门狗复位：启动即停机 */
    check_dark();
    CHECK(bsp_persist.trap_cause == 7 && a_toggles >= 40);
    CHECK(boot(SFT) && bsp_info().traps == 0);      /* LinkE 重新烧录后能跑 */
}

static void counting_restarts(void) {
    bsp_persist.traps = 3;
    CHECK(boot(POR) && bsp_info().traps == 0);
    bsp_persist.traps = 3;
    CHECK(boot(PIN) && bsp_info().traps == 0);
    bsp_persist.traps = 2;
    CHECK(boot(DOG) && bsp_info().traps == 2);      /* 主循环卡死不算异常，也不清零 */
    millis = TRAP_FORGIVE_MS - 1;
    bsp_disp_poll();
    CHECK(bsp_info().traps == 2);
    millis++;
    bsp_disp_poll();
    CHECK(bsp_info().traps == 0);
}

static void crystal_loss_keeps_count(void) {
    bsp_persist.traps = 2;
    CHECK(boot(DOG));
    if (!setjmp(on_reset)) bsp_nmi();
    CHECK(boot(SFT) && bsp_clock() == BSP_CLK_HSI && bsp_info().traps == 2);
    crystal = false;
    CHECK(boot(POR) && bsp_clock() == BSP_CLK_HSI && bsp_hclk_hz() == 96000000);
    crystal = true;
}

static void v33_low_locks_display(void) {
    CHECK(boot(POR));
    display_on();
    hw.pwr.CSR = PWR_CSR_PVDO;
    bsp_pvd();                              /* 中断里就已断电，不等主循环 */
    check_dark();
    CHECK(bl_off_at < power_off_at);
    hw.pwr.CSR = 0;
    CHECK(bsp_disp_poll() == BSP_DISP_LOCKED && bsp_disp_lock() == BSP_LOCK_V33_LOW);
    CHECK(!bsp_disp_power(true) && !powered());
    bsp_backlight(255);
    CHECK(!lit());

    CHECK(boot(POR) && bsp_disp_power(true) && powered());
    CHECK(boot(POR));                       /* 上电途中被拖到复位 */
    CHECK(bsp_disp_lock() == BSP_LOCK_RESET_IN_RAMP && !bsp_disp_power(true));
    CHECK(boot(PIN) && bsp_disp_power(true));
}

int main(void) {
    three_traps_really_stop();
    counting_restarts();
    crystal_loss_keeps_count();
    v33_low_locks_display();
    puts("bsp 异常与供电测试通过");
    return 0;
}
