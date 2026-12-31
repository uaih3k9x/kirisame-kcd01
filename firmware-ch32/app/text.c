#include "text.h"
#include <string.h>

/* 五列点阵，低位在上。前 46 个沿用旧固件，末尾补了曲名常见的几个符号。 */
static const uint8_t ascii[][5] = {
    {62,65,65,65,62},{0,66,127,64,0},{98,81,73,73,70},{34,65,73,73,54},
    {24,20,18,127,16},{39,69,69,69,57},{62,73,73,73,48},{1,113,9,5,3},
    {54,73,73,73,54},{6,73,73,73,62},
    {126,9,9,9,126},{127,73,73,73,54},{62,65,65,65,34},{127,65,65,34,28},
    {127,73,73,73,65},{127,9,9,9,1},{62,65,73,73,122},{127,8,8,8,127},
    {0,65,127,65,0},{32,64,65,63,1},{127,8,20,34,65},{127,64,64,64,64},
    {127,2,12,2,127},{127,4,8,16,127},{62,65,65,65,62},{127,9,9,9,6},
    {62,65,81,33,94},{127,9,25,41,70},{38,73,73,73,50},{1,1,127,1,1},
    {63,64,64,64,63},{31,32,64,32,31},{127,32,24,32,127},{99,20,8,20,99},
    {3,4,120,4,3},{97,81,73,69,67},
    {0},{8,8,8,8,8},{0,0,96,0,0},{0,0,36,0,0},{64,32,16,8,4},
    {2,1,81,9,6},{0,0,95,0,0},{0,64,32,0,0},{8,8,62,8,8},{64,64,64,64,64},
    {0,4,3,0,0},{0,28,34,65,0},{0,65,34,28,0},{54,73,85,34,80}
};
static const char symbols[] = " -.:/?!,+_'()&";

static const uint8_t *narrow(uint32_t c) {
    if (c >= 'a' && c <= 'z') c -= 32;
    if (c >= '0' && c <= '9') return ascii[c - '0'];
    if (c >= 'A' && c <= 'Z') return ascii[c - 'A' + 10];
    const char *r = c && c < 128 ? strchr(symbols, (int)c) : NULL;
    return ascii[36 + (r ? r - symbols : 5)];
}

/* 输入已由协议层验证为合法 UTF-8；程序内置字符串都是 ASCII。 */
static uint32_t next_cp(const uint8_t **cur) {
    uint32_t c = *(*cur)++;
    if (c < 128) return c;
    unsigned n = c < 224 ? 1 : c < 240 ? 2 : 3;
    c &= 0x7fu >> (n + 1);
    while (n--) c = (c << 6) | (*(*cur)++ & 63u);
    return c;
}

static struct { uint32_t cp, used; uint8_t bits[32]; } cache[CACHE_MAX];
static uint32_t clock_, generation;
static uint32_t missing[CELL_MAX];
static unsigned nmissing;

void glyph_cache_reset(void) {
    memset(cache, 0, sizeof cache);
    nmissing = 0;
    generation++;
}
uint32_t glyph_cache_generation(void) { return generation; }
uint32_t glyph_take_missing(void) { return nmissing ? missing[--nmissing] : 0; }

void glyph_cache_put(uint32_t cp, const uint8_t bits[32]) {
    unsigned at = 0;
    for (unsigned i = 0; i < CACHE_MAX; i++) {
        if (cache[i].cp == cp) { at = i; break; }
        if (cache[i].used < cache[at].used) at = i;
    }
    cache[at].cp = cp;
    cache[at].used = ++clock_;
    memcpy(cache[at].bits, bits, 32);
    generation++;
}

static bool wide_glyph(uint32_t cp, uint8_t bits[32]) {
    if (kcd_glyph(cp, bits)) return true;
    for (unsigned i = 0; i < CACHE_MAX; i++) if (cache[i].cp == cp) {
        cache[i].used = ++clock_;
        memcpy(bits, cache[i].bits, 32);
        return true;
    }
    for (unsigned i = 0; i < 16; i++) {
        bool edge = i == 1 || i == 14;
        bits[2 * i] = i < 1 || i > 14 ? 0 : edge ? 0x7f : 0x40;
        bits[2 * i + 1] = i < 1 || i > 14 ? 0 : edge ? 0xfe : 2;
    }
    for (unsigned i = 0; i < nmissing; i++) if (missing[i] == cp) return false;
    if (nmissing < CELL_MAX) missing[nmissing++] = cp;
    return false;
}

unsigned text_width(const char *s) {
    unsigned w = 0;
    for (const uint8_t *p = (const uint8_t *)s; *p;) w += next_cp(&p) < 128 ? 8 : 16;
    return w;
}

void text_layout(layout_t *out, const char *s, int x) {
    out->n = 0;
    out->missing = false;
    for (const uint8_t *p = (const uint8_t *)s; *p && x < SCREEN_W;) {
        uint32_t cp = next_cp(&p);
        int w = cp < 128 ? 8 : 16;
        if (x + w > 0 && out->n < CELL_MAX) {
            cell_t *g = &out->cell[out->n++];
            g->x = (int16_t)x;
            g->w = (uint8_t)w;
            if (w == 16) {
                if (!wide_glyph(cp, g->bits)) out->missing = true;
            } else {
                const uint8_t *d = narrow(cp);
                memset(g->bits, 0, sizeof g->bits);
                for (unsigned i = 0; i < 14; i++) for (unsigned j = 0; j < 5; j++)
                    if (d[j] & (1u << (i / 2))) g->bits[2 * i + 2] |= (uint8_t)(64 >> j);
            }
        }
        x += w;
    }
}

void text_row(const layout_t *t, unsigned y, uint16_t color, uint16_t line[SCREEN_W]) {
    for (unsigned i = 0; i < t->n; i++) {
        const cell_t *g = &t->cell[i];
        unsigned bits = (unsigned)g->bits[2 * y] << 8 | g->bits[2 * y + 1];
        for (int x = g->x; bits & 0xffff; x++, bits <<= 1)
            if ((bits & 0x8000) && x >= 0 && x < SCREEN_W) line[x] = color;
    }
}

void digits_blank(uint8_t seg[8]) { memset(seg, 1, 8); }

void digits_time(const player_t *p, bool remain, uint8_t seg[8]) {
    static const uint8_t font[] = {0x7e,0x30,0x6d,0x79,0x33,0x5b,0x5f,0x70,0x7f,0x7b};
    uint32_t f = remain ? (p->total > p->pos ? p->total - p->pos : 0) : p->pos;
    uint32_t v[4] = {p->track, f / 4500, f / 75 % 60, f % 75};
    for (unsigned i = 0; i < 4; i++) {
        seg[2 * i] = font[v[i] / 10];
        seg[2 * i + 1] = font[v[i] % 10];
    }
    if (remain) seg[1] |= 128;    /* 轨号末尾亮点代表剩余时间 */
    seg[3] |= 128;
    seg[5] |= 128;
}
