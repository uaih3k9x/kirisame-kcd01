/* 假板子：按真实约束检查调用方，违约直接断言失败。 */
#include "fake_bsp.h"
#include <assert.h>
#include <string.h>
struct fake fake;
bsp_lcd_cfg_t bsp_lcd_cfg = {18, 82, 0x60, true};
void fake_reset(void) { memset(&fake, 0, sizeof fake); fake.dma_ms = 3; }
void fake_feed(const char *s) {
    while (*s) {
        fake.rx[fake.rx_head++ % sizeof fake.rx] = (uint8_t)*s++;
        assert(fake.rx_head - fake.rx_tail <= sizeof fake.rx);
    }
}
void bsp_init(void) {}
bsp_clock_t bsp_clock(void) { return BSP_CLK_HSE; }
uint32_t bsp_hclk_hz(void) { return 96000000; }
uint32_t bsp_millis(void) { return fake.ms; }
void bsp_delay_ms(uint32_t ms) { (void)ms; assert(!"app 不得忙等"); }
uint32_t bsp_vdd_mv(void) { return 3300; }
uint8_t bsp_keys_raw(void) { return fake.keys; }
uint16_t bsp_encoder(void) { return fake.enc; }
bool bsp_disp_power(bool on) {
    if (!on) {
        assert(fake.backlight == 0);
        if (fake.disp != BSP_DISP_LOCKED) fake.disp = BSP_DISP_OFF;
        fake.dma_busy = false;
        return true;
    }
    assert(fake.configured && !fake.suspended);
    if (fake.disp == BSP_DISP_LOCKED) return false;
    fake.disp = BSP_DISP_RAMP; fake.ramp_at = fake.ms; fake.power_ons++;
    memset(fake.fb, 0xff, sizeof fake.fb);          /* 掉电后显存内容不可信 */
    memset(fake.seg, 0xff, sizeof fake.seg);
    return true;
}
bsp_disp_t bsp_disp_poll(void) {
    if (fake.inject_lock && fake.disp != BSP_DISP_OFF) {
        fake.disp = BSP_DISP_LOCKED; fake.lock = BSP_LOCK_V33_LOW; fake.backlight = 0;
    }
    if (fake.disp == BSP_DISP_RAMP && fake.ms - fake.ramp_at >= 100) fake.disp = BSP_DISP_ON;
    return fake.disp;
}
bsp_lock_t bsp_disp_lock(void) { return fake.lock; }
void bsp_backlight(uint8_t level) { fake.backlight = fake.disp == BSP_DISP_ON ? level : 0; }
void bsp_lcd_init_start(void) { assert(fake.disp == BSP_DISP_ON); fake.lcd_inits++; fake.init_at = fake.ms; }
bool bsp_lcd_init_done(void) { return !fake.init_stuck && fake.ms - fake.init_at >= 500; }
bool bsp_lcd_cmd(uint8_t c, const uint8_t *a, size_t n) { (void)c; (void)a; (void)n; return true; }
bool bsp_lcd_window(uint16_t x, uint16_t y, uint16_t w, uint16_t h) {
    assert(!bsp_lcd_busy());
    assert(x == 0 && w == BSP_LCD_W && h && y + h <= BSP_LCD_H);
    fake.win_y = y; fake.win_h = h;
    return fake.disp == BSP_DISP_ON;
}
bool bsp_lcd_pixels(const uint16_t *px, size_t n) {
    assert(!fake.dma_busy && n == (size_t)fake.win_h * BSP_LCD_W && n <= 8 * BSP_LCD_W);
    fake.dma_src = px; fake.dma_n = n; fake.dma_busy = true;
    fake.dma_until = fake.ms + fake.dma_ms;
    memcpy(fake.dma_copy, px, 2 * n);
    return true;
}
bool bsp_lcd_busy(void) {
    if (!fake.dma_busy) return false;
    assert(!memcmp(fake.dma_copy, fake.dma_src, 2 * fake.dma_n)); /* 发送期间不得改缓冲 */
    if (fake.dma_stuck || (int32_t)(fake.ms - fake.dma_until) < 0) return true;
    memcpy(fake.fb[fake.win_y], fake.dma_src, 2 * fake.dma_n);
    fake.dma_busy = false; fake.bands++;
    return false;
}
bool bsp_lcd_wait(uint32_t t) { assert(t == 0); bool ok = !bsp_lcd_busy(); fake.dma_busy = false; return ok; }
bool bsp_digits_init(void) { assert(fake.disp == BSP_DISP_ON); fake.digits_inits++; memset(fake.seg, 0, 8); return true; }
bool bsp_digits_write(const uint8_t s[8]) { assert(fake.disp == BSP_DISP_ON); memcpy(fake.seg, s, 8); fake.digits_writes++; return true; }
bool bsp_digits_intensity(uint8_t l) { return l < 16; }
bool bsp_digits_test(bool on) { (void)on; return true; }
void bsp_lamp(bsp_lamp_t l, bool on) { fake.lamp[l] = on; }
bool bsp_usb_start(void) { return true; }
bool bsp_usb_configured(void) { return fake.configured; }
bool bsp_usb_suspended(void) { return fake.suspended; }
bool bsp_usb_open(void) { return fake.configured && !fake.suspended && fake.dtr; }
void bsp_usb_flush_tx(void) { fake.flushes++; }
size_t bsp_usb_write(const void *d, size_t n) {
    assert(bsp_usb_open());
    if (fake.tx_full || fake.tx_len + n >= sizeof fake.tx) return 0;
    memcpy(fake.tx + fake.tx_len, d, n); fake.tx_len += n; fake.tx[fake.tx_len] = 0;
    return n;
}
size_t bsp_usb_read(void *d, size_t cap) {
    size_t n = 0;
    while (n < cap && fake.rx_tail != fake.rx_head) ((uint8_t *)d)[n++] = fake.rx[fake.rx_tail++ % sizeof fake.rx];
    return n;
}
void bsp_wdg_start(uint32_t ms) { fake.wdg_ms = ms; }
void bsp_wdg_feed(void) { fake.feeds++; }
bsp_info_t bsp_info(void) { return (bsp_info_t){.reset_flags = fake.reset}; }
