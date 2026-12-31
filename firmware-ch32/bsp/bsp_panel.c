/* LCD（SPI1 + DMA1 通道 3）与数码管（SPI2）。两者都是只写，没有回读。
 * 脚位均为默认映射，不写 AFIO_PCFR1。 */
#include "bsp_private.h"

bsp_lcd_cfg_t bsp_lcd_cfg = { 18, 82, 0x60, true };

#define CS(on)  pin_set(GPIOA, 4, !(on))
#define DC(on)  pin_set(GPIOA, 6, on)
#define RST(on) pin_set(GPIOB, 0, on)

enum { SPI_BASE = SPI_CTLR1_SSM | SPI_CTLR1_SSI | SPI_CTLR1_MSTR };
/* SPI1 = PCLK2/8：HCLK 48 MHz 时 6 MHz，96 MHz 时 12 MHz。首板先低速。 */
enum { LCD_BR = 2u << 3 };
/* SPI2 = PCLK1/16 = 3 MHz（两种 HCLK 下 PCLK1 都是 48 MHz）。XL7219 上限 10 MHz。 */
enum { DIG_BR = 3u << 3 };

static bool dma_active;

static bool ready(void) { return bsp_disp_poll() == BSP_DISP_ON; }

static void lcd_mode(bool wide) {
    SPI1->CTLR1 = SPI_BASE | LCD_BR;    /* 改 DFF 前必须先关 SPE */
    SPI1->CTLR1 = (uint16_t)(SPI_BASE | LCD_BR | (wide ? SPI_CTLR1_DFF : 0) | SPI_CTLR1_SPE);
}

static void lcd_stop(void) {
    DMA1_Channel3->CFGR = 0;
    DMA1->INTFCR = 0xfu << 8;
    SPI1->CTLR2 = 0;
    CS(false);
    dma_active = false;
}

static bool lcd_drain(void) {
    return bsp_wait16(&SPI1->STATR, SPI_STATR_TXE, SPI_STATR_TXE, 2) &&
           bsp_wait16(&SPI1->STATR, SPI_STATR_BSY, 0, 2);
}

bool bsp_lcd_busy(void) {
    if (!dma_active) return false;
    if (!ready()) {
        lcd_stop();
        return false;
    }
    if (!(DMA1->INTFR & (1u << 9))) return true;    /* TCIF3 */
    if (!(SPI1->STATR & SPI_STATR_TXE) || (SPI1->STATR & SPI_STATR_BSY)) return true;
    lcd_stop();
    return false;
}

bool bsp_lcd_wait(uint32_t timeout_ms) {
    uint32_t t0 = bsp_millis();
    while (bsp_lcd_busy()) {
        if (bsp_millis() - t0 > timeout_ms) {
            lcd_stop();
            return false;
        }
    }
    return ready();
}

bool bsp_lcd_cmd(uint8_t cmd, const uint8_t *args, size_t n) {
    bool ok;
    if (!ready() || !bsp_lcd_wait(100)) return false;
    lcd_mode(false);
    DC(false);
    CS(true);
    SPI1->DATAR = cmd;
    ok = lcd_drain();
    DC(true);
    for (size_t i = 0; ok && i < n; i++) {
        SPI1->DATAR = args[i];
        ok = lcd_drain();
    }
    CS(false);
    return ok;
}

bool bsp_lcd_window(uint16_t x, uint16_t y, uint16_t w, uint16_t h) {
    if (!w || !h || x + w > BSP_LCD_W || y + h > BSP_LCD_H) return false;
    uint16_t x0 = (uint16_t)(x + bsp_lcd_cfg.x0), x1 = (uint16_t)(x0 + w - 1);
    uint16_t y0 = (uint16_t)(y + bsp_lcd_cfg.y0), y1 = (uint16_t)(y0 + h - 1);
    uint8_t col[4] = { (uint8_t)(x0 >> 8), (uint8_t)x0, (uint8_t)(x1 >> 8), (uint8_t)x1 };
    uint8_t row[4] = { (uint8_t)(y0 >> 8), (uint8_t)y0, (uint8_t)(y1 >> 8), (uint8_t)y1 };
    return bsp_lcd_cmd(0x2a, col, 4) && bsp_lcd_cmd(0x2b, row, 4) && bsp_lcd_cmd(0x2c, NULL, 0);
}

bool bsp_lcd_pixels(const uint16_t *px, size_t n) {
    if (!n || n > 65535 || !ready() || !bsp_lcd_wait(100)) return false;
    lcd_mode(true);     /* 16 位帧，高字节先出，正好是 ST7789 的 RGB565 字节序 */
    DC(true);
    CS(true);
    DMA1->INTFCR = 0xfu << 8;
    DMA1_Channel3->PADDR = (uint32_t)&SPI1->DATAR;
    DMA1_Channel3->MADDR = (uint32_t)px;
    DMA1_Channel3->CNTR = n;
    FENCE();
    DMA1_Channel3->CFGR = DMA_CFGR1_DIR | DMA_CFGR1_MINC | DMA_CFGR1_PSIZE_0 |
                          DMA_CFGR1_MSIZE_0 | DMA_CFGR1_PL_0 | DMA_CFGR1_EN;
    SPI1->CTLR2 = SPI_CTLR2_TXDMAEN;
    dma_active = true;
    return true;
}

/* 最小初始化序列沿用旧固件的 ST7789P3 假设，未按批次调电压和伽马。 */
static uint8_t init_phase;
static uint32_t init_due;

void bsp_lcd_init_start(void) {
    RCC->APB2PCENR |= RCC_SPI1EN;
    RCC->AHBPCENR |= RCC_DMA1EN;
    if (dma_active) lcd_stop();
    init_phase = 0;
    init_due = bsp_millis();
}

bool bsp_lcd_init_done(void) {
    uint32_t now = bsp_millis();
    uint8_t fmt = 0x55;
    if (init_phase == 6) return true;
    if (!ready() || (int32_t)(now - init_due) < 0) return false;
    switch (init_phase) {
    case 0: RST(false); init_due = now + 20; break;
    case 1: RST(true); init_due = now + 150; break;
    case 2: bsp_lcd_cmd(0x11, NULL, 0); init_due = now + 150; break;
    case 3:
        bsp_lcd_cmd(0x3a, &fmt, 1);
        bsp_lcd_cmd(0x36, &bsp_lcd_cfg.madctl, 1);
        bsp_lcd_cmd(bsp_lcd_cfg.invert ? 0x21 : 0x20, NULL, 0);
        bsp_lcd_cmd(0x13, NULL, 0);
        init_due = now + 20;
        break;
    case 4: bsp_lcd_cmd(0x29, NULL, 0); init_due = now + 120; break;
    default: break;
    }
    init_phase++;
    return init_phase == 6;
}

/* ---- 数码管 ---- */
static bool dig(uint8_t reg, uint8_t value) {
    bool ok;
    if (!ready()) return false;
    pin_set(GPIOB, 12, false);
    SPI2->DATAR = (uint16_t)(reg << 8 | value);
    ok = bsp_wait16(&SPI2->STATR, SPI_STATR_TXE, SPI_STATR_TXE, 2) &&
         bsp_wait16(&SPI2->STATR, SPI_STATR_BSY, 0, 2);
    pin_set(GPIOB, 12, true);           /* 上升沿锁存 */
    return ok;
}

bool bsp_digits_init(void) {
    static const uint8_t blank[8];
    RCC->APB1PCENR |= RCC_SPI2EN;
    SPI2->CTLR1 = SPI_BASE | DIG_BR | SPI_CTLR1_DFF;
    SPI2->CTLR1 = SPI_BASE | DIG_BR | SPI_CTLR1_DFF | SPI_CTLR1_SPE;
    /* 先关断再配置：测试关、关断、不译码、扫 8 位、最低亮度、清空，最后打开。 */
    return dig(0x0f, 0) && dig(0x0c, 0) && dig(0x09, 0) && dig(0x0b, 7) &&
           dig(0x0a, 0) && bsp_digits_write(blank) && dig(0x0c, 1);
}

bool bsp_digits_write(const uint8_t seg[8]) {
    for (uint8_t i = 0; i < 8; i++)
        if (!dig((uint8_t)(i + 1), seg[i])) return false;
    return true;
}

bool bsp_digits_intensity(uint8_t level) { return dig(0x0a, level & 15); }
bool bsp_digits_test(bool on) { return dig(0x0f, on); }
