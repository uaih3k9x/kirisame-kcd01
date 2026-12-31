#ifndef FAKE_BSP_H
#define FAKE_BSP_H
#include "../bsp/bsp.h"
extern struct fake {
    uint32_t ms;
    uint8_t keys; uint16_t enc;
    bool configured, suspended, dtr, tx_full;
    uint8_t rx[8192]; size_t rx_head, rx_tail;
    char tx[65536]; size_t tx_len; unsigned flushes;
    bsp_disp_t disp; bool inject_lock; uint32_t ramp_at; unsigned power_ons;
    uint8_t backlight; bool lamp[BSP_LAMP_COUNT];
    uint8_t seg[8]; unsigned digits_inits, digits_writes;
    uint16_t fb[BSP_LCD_H][BSP_LCD_W];
    unsigned lcd_inits, bands; uint32_t init_at;
    bool dma_stuck, dma_busy, init_stuck; uint32_t dma_until; unsigned dma_ms;
    const uint16_t *dma_src; size_t dma_n; uint16_t dma_copy[8 * BSP_LCD_W];
    uint16_t win_y, win_h;
    unsigned feeds; uint32_t wdg_ms;
    uint32_t reset; bsp_lock_t lock;
} fake;
void fake_reset(void);
void fake_feed(const char *s);
#endif
