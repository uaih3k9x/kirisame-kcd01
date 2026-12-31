/* KCD-01 W1（CH32V305CCT6）板级接口。引脚以 B2/W1/electronics/wiring.csv 为准。
 * 本头文件只依赖标准类型，主机测试可直接包含，并自行提供假实现。
 * 除注明外，所有函数只在主循环调用，不能在中断里调用；不会无限等待。 */
#ifndef KCD_BSP_H
#define KCD_BSP_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- 时钟与时间 ---- */
typedef enum {
    BSP_CLK_HSE,      /* 8 MHz 晶体 + PLL 96 MHz，USB 时钟合规 */
    BSP_CLK_HSI,      /* 晶体未起振或已失效：内部 RC + PLL 96 MHz。
                       * RC 精度 +-1.6%（0..70 度），USB 全速设备要求 +-0.25%，
                       * 所以 USB 可以试，但不保证能枚举 */
    BSP_CLK_HSI_RAW   /* PLL 也没锁定：HCLK 8 MHz，USB 不可用 */
} bsp_clock_t;

/* 上电第一件事。引脚进入安全状态：显示供电关、背光关、灯灭。不启动 USB。 */
void bsp_init(void);
bsp_clock_t bsp_clock(void);
uint32_t bsp_hclk_hz(void);          /* 体检固件 48 MHz，正式固件 96 MHz，不要写死 */
uint32_t bsp_millis(void);          /* 约 49.7 天回绕，用减法比较 */
void bsp_delay_ms(uint32_t ms);     /* 忙等，期间仍监视显示供电 */
uint32_t bsp_vdd_mv(void);          /* 由内部基准反推 V33，失败返回 0 */

typedef struct {
    uint32_t boots;          /* 本次上电以来的启动次数 */
    uint32_t reset_flags;    /* RCC_RSTSCKR 的复位标志 */
    uint32_t traps;          /* 异常次数。满 3 次停机：显示断电，A 灯快闪，自己喂狗，不再复位。
                              * 断电或按复位键重新计数；连续正常运行 10 分钟清零 */
    uint8_t ram_mode;        /* 选择字 USER[7:5]，决定 Flash 与 RAM 的划分，只读 */
    bool after_trap;         /* 本次启动是由异常引起的 */
} bsp_info_t;
bsp_info_t bsp_info(void);

/* ---- SDI 打印：经 PA13 由 WCH-LinkE 读取 ----
 * 从不等待。没有 LinkE 接收时，缓冲满后丢弃新内容。 */
void bsp_sdi_write(const char *s, size_t n);
void bsp_sdi_poll(void);

/* ---- 独立看门狗 ----
 * 启动后无法停止。时基为内部 LSI，偏差大，实际超时按标称的六成到一倍半估计。
 * 调试器暂停内核时，看门狗也停。 */
void bsp_wdg_start(uint32_t ms);    /* 1..26000 */
void bsp_wdg_feed(void);

/* ---- 按键与编码器 ---- */
enum {
    BSP_KEY_CUE    = 1u << 0,   /* PB9  */
    BSP_KEY_PLAY   = 1u << 1,   /* PB8  */
    BSP_KEY_TIME   = 1u << 2,   /* PB5  */
    BSP_KEY_MODE   = 1u << 3,   /* PB4  */
    BSP_KEY_SCREEN = 1u << 4,   /* PB3  */
    BSP_KEY_PUSH   = 1u << 5,   /* PA15，旋钮按下 */
    BSP_KEY_ALL    = 0x3f
};
uint8_t bsp_keys_raw(void);         /* 1 = 按下，未消抖 */
uint16_t bsp_encoder(void);         /* TIM2 四倍频累计值，会回绕；用 (int16_t)(新-旧) */

/* ---- 显示供电（屏、数码管共用，DISP_EN = PA8） ----
 * 硬件没有任何手段检测显示支路短路或过流：U7（TPS22918）没有故障输出，
 * V5、LCD_3V3 也没接 ADC。LOCKED 只来自两个间接迹象：V33 跌落，或上次上电途中
 * 板子复位。没有 LOCKED 不代表显示供电正常。
 * 一旦 LOCKED，背光、供电已关，总线已停在安全电平，直到下次复位都不会再开。 */
typedef enum { BSP_DISP_OFF, BSP_DISP_RAMP, BSP_DISP_ON, BSP_DISP_LOCKED } bsp_disp_t;
typedef enum { BSP_LOCK_NONE, BSP_LOCK_V33_LOW, BSP_LOCK_RESET_IN_RAMP } bsp_lock_t;
bool bsp_disp_power(bool on);       /* 开启后先进 RAMP；已 LOCKED 时返回 false */
bsp_disp_t bsp_disp_poll(void);     /* 主循环每轮调用，约 100 ms 后 RAMP 变 ON */
bsp_lock_t bsp_disp_lock(void);      /* 锁定原因 */
bool bsp_v33_low(void);             /* V33 低于约 2.96 V。只能发现 3.3 V 跌落，发现不了显示支路短路 */
void bsp_backlight(uint8_t level);  /* 0..255；供电不是 ON 时强制为 0 */

/* ---- LCD：SPI1 + DMA，284x76 横屏，RGB565 ----
 * 像素用本机字节序 uint16_t。缓冲区须在 RAM 中，DMA 期间必须保持不变。
 * 供电不是 ON 时，总线函数返回 false，且不驱动引脚。 */
enum { BSP_LCD_W = 284, BSP_LCD_H = 76 };
typedef struct { uint16_t x0, y0; uint8_t madctl; bool invert; } bsp_lcd_cfg_t;
extern bsp_lcd_cfg_t bsp_lcd_cfg;   /* 默认 {18, 82, 0x60, true}，首板待核实 */
void bsp_lcd_init_start(void);
bool bsp_lcd_init_done(void);       /* 非阻塞，每轮调用直到 true，约 0.5 s */
bool bsp_lcd_cmd(uint8_t cmd, const uint8_t *args, size_t n);
bool bsp_lcd_window(uint16_t x, uint16_t y, uint16_t w, uint16_t h); /* 含 RAMWR */
bool bsp_lcd_pixels(const uint16_t *px, size_t n);  /* 启动 DMA 后立即返回，n <= 65535 */
bool bsp_lcd_busy(void);
bool bsp_lcd_wait(uint32_t timeout_ms);             /* 超时会中止 DMA 并返回 false */

/* ---- 数码管：XL7219，只写，无回读 ----
 * 每字节 bit7=DP，bit6..0 = A B C D E F G；seg[0] 为最左位。 */
bool bsp_digits_init(void);         /* 供电 ON 后调用，亮度最低，内容全灭 */
bool bsp_digits_write(const uint8_t seg[8]);
bool bsp_digits_intensity(uint8_t level_0_15);
bool bsp_digits_test(bool on);      /* 芯片自带的全亮测试 */

/* ---- 指示灯，高有效，由 V33 供电 ---- */
typedef enum { BSP_LAMP_CUE, BSP_LAMP_PLAY, BSP_LAMP_A, BSP_LAMP_B, BSP_LAMP_COUNT } bsp_lamp_t;
void bsp_lamp(bsp_lamp_t lamp, bool on);

/* ---- USB CDC（USBFS，PA11/PA12），中断收发 ---- */
bool bsp_usb_start(void);           /* 时钟不可用时返回 false */
bool bsp_usb_configured(void);      /* 主机已完成枚举；挂起期间仍为 true */
bool bsp_usb_open(void);            /* 已枚举、未挂起，且主机拉起 DTR */
bool bsp_usb_suspended(void);       /* 总线挂起，与“端口没打开”无关 */
void bsp_usb_flush_tx(void);        /* 丢弃尚未发出的内容；已交给硬件的一包不撤回。
                                     * DTR 落下和挂起时不会自动清，由调用者决定 */
size_t bsp_usb_write(const void *data, size_t n); /* 放得下才整块接收，否则返回 0 */
size_t bsp_usb_read(void *data, size_t cap);      /* 非阻塞；缓冲满时向主机回 NAK，不丢数据 */
#endif
