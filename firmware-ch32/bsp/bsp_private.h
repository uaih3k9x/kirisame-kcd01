#ifndef KCD_BSP_PRIVATE_H
#define KCD_BSP_PRIVATE_H
#include "bsp.h"
#include "ch32v30x.h"

/* GPIO 配置半字节：MODE[1:0] | CNF[1:0]<<2（RM 10.3.1.1）。 */
enum {
    PIN_FLOAT = 0x4, PIN_PULL = 0x8,        /* 上拉或下拉由 OUTDR 决定 */
    PIN_OUT = 0x2,                          /* 推挽，2 MHz */
    PIN_OUT_FAST = 0x1,                     /* 推挽，10 MHz */
    PIN_AF = 0xb                            /* 复用推挽，50 MHz */
};
void pin_mode(GPIO_TypeDef *port, unsigned n, unsigned cfg);
static inline void pin_set(GPIO_TypeDef *port, unsigned n, bool on) {
    port->BSHR = 1u << (on ? n : n + 16);
}

/* 主机测试（tests/test_core.c）会顶替这几个宏。 */
#ifndef KCD_FAKE_CPU
#define IRQ_SAVE()      ({ uint32_t s_; __asm__ volatile("csrrci %0, mstatus, 8" : "=r"(s_)); s_; })
#define IRQ_RESTORE(s)  __asm__ volatile("csrs mstatus, %0" : : "r"((s) & 8))
#define CSR_READ(name)  ({ uint32_t v_; __asm__ volatile("csrr %0, " name : "=r"(v_)); v_; })
#define CSR_SET(name,v) __asm__ volatile("csrs " name ", %0" : : "r"(v))
#define NOINIT          __attribute__((section(".noinit.bsp")))
#define FENCE()         __asm__ volatile("fence")
#endif

/* 位于 RAM 起始处，启动代码不清零。只靠魔数判断有效；掉电久了内容会丢。 */
typedef struct {
    uint32_t magic;
    uint32_t boots;
    uint32_t ramp;          /* 显示上电途中为 RAMP_MARK */
    uint32_t force_hsi;     /* 运行中晶振失效后置 1，下次启动用一次 HSI */
    uint32_t reset_flags;
    uint32_t traps;         /* 计数规则见 logic.h 的 traps_at_boot */
    uint32_t trap_cause, trap_pc, trap_value;
    uint32_t trapped;       /* 刚刚因异常复位，下次启动读取后清零 */
} bsp_persist_t;
enum { RAMP_MARK = 0x52414d50 };
extern volatile bsp_persist_t bsp_persist;

/* 轮询 (*reg & mask) == value，最多 ms 毫秒。中断是否开启都可用。 */
bool bsp_wait(volatile uint32_t *reg, uint32_t mask, uint32_t value, uint32_t ms);
bool bsp_wait16(volatile uint16_t *reg, uint16_t mask, uint16_t value, uint32_t ms);
void bsp_irq_enable(unsigned irq);
void bsp_irq_disable(unsigned irq);
void bsp_panel_pins(bool active);   /* 屏与数码管总线：接管或放回停车状态 */
void bsp_panel_kill(void);          /* 依次关背光、断电、总线停车，可在中断里调用 */
/* 向量表入口，见 startup.S。 */
void bsp_systick(void);
void bsp_nmi(void);
void bsp_trap(void);
void bsp_pvd(void);
void bsp_usbfs(void);
#endif
