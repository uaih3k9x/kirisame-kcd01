/* 应用主体。app_step 每轮主循环调用一次，不等待任何外设。 */
#ifndef KCD_APP_H
#define KCD_APP_H
#include "view.h"
#include "bsp.h"
enum {
    BAND_H = 8, BANDS = (BSP_LCD_H + BAND_H - 1) / BAND_H,
    LCD_STUCK_MS = 100, LCD_INIT_TTL_MS = 2000, LCD_RETRY = 3,
    WDG_TIMEOUT_MS = 2000, WDG_FEED_MS = 100, RX_BUDGET = 256,
    GLYPH_RETRY_MS = 1000, GLYPH_GIVE_UP = 48
};
#ifndef APP_BACKLIGHT
#define APP_BACKLIGHT 128          /* 首板先半亮，满亮要等供电实测 */
#endif
#ifndef APP_DIGIT_LEVEL
#define APP_DIGIT_LEVEL 1          /* 沿用旧固件 */
#endif
void app_init(void);
void app_step(void);
#endif
