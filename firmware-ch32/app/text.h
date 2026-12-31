/* 文字排版与逐行光栅化。字形来源依次为内置 5x7 ASCII、内置 16x16 子集、主机下发缓存。 */
#ifndef KCD_TEXT_H
#define KCD_TEXT_H
#include "proto.h"
enum { SCREEN_W = 284, SCREEN_H = 76, GLYPH_H = 16, CELL_MAX = 38, CACHE_MAX = 128 };
typedef struct { int16_t x; uint8_t w; uint8_t bits[32]; } cell_t;
typedef struct {
    cell_t cell[CELL_MAX];
    uint8_t n;
    bool missing;                 /* 本行有方框占位，字形到达后要重排 */
} layout_t;

/* glyphs.c 提供 */
bool kcd_glyph(uint32_t cp, uint8_t out[32]);

void glyph_cache_reset(void);
void glyph_cache_put(uint32_t cp, const uint8_t bits[32]);
uint32_t glyph_cache_generation(void);
/* 取一个本次可见却没有字形的码点；没有则返回 0。取走即清除。 */
uint32_t glyph_take_missing(void);

unsigned text_width(const char *s);
/* 只排可见范围内的字；x 可以为负，用于滚动。 */
void text_layout(layout_t *out, const char *s, int x);
/* 把字形第 y 行（0..15）叠加到一行像素。 */
void text_row(const layout_t *t, unsigned y, uint16_t color, uint16_t line[SCREEN_W]);
/* 数码管段码，bit7=DP，bit6..0=ABCDEFG。 */
void digits_blank(uint8_t seg[8]);
void digits_time(const player_t *p, bool remain, uint8_t seg[8]);
#endif
