#include "pattern.h"

enum { RED = 0xf800, GREEN = 0x07e0, BLUE = 0x001f, WHITE = 0xffff, YELLOW = 0xffe0 };

static uint16_t frame_pixel(unsigned x, unsigned y) {
    static const uint8_t f[7] = { 0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x10 };   /* 5x7 的 F */
    enum { SCALE = 6, X0 = (PAT_W - 5 * SCALE) / 2, Y0 = (PAT_H - 7 * SCALE) / 2, BOX = 12 };
    if (x == 0 || y == 0 || x == PAT_W - 1 || y == PAT_H - 1) return WHITE;
    if (y >= 3 && y < 3 + BOX) {
        if (x >= 3 && x < 3 + BOX) return RED;
        if (x >= PAT_W - 3 - BOX && x < PAT_W - 3) return GREEN;
    }
    if (y >= PAT_H - 3 - BOX && y < PAT_H - 3) {
        if (x >= 3 && x < 3 + BOX) return BLUE;
        if (x >= PAT_W - 3 - BOX && x < PAT_W - 3) return WHITE;
    }
    if (x >= X0 && x < X0 + 5 * SCALE && y >= Y0 && y < Y0 + 7 * SCALE &&
        (f[(y - Y0) / SCALE] & (0x10 >> ((x - X0) / SCALE)))) return YELLOW;
    return 0;
}

void pattern_row(pattern_t pat, unsigned y, uint16_t out[PAT_W]) {
    static const uint16_t solid[] = { RED, GREEN, BLUE, WHITE, 0 };
    for (unsigned x = 0; x < PAT_W; x++)
        out[x] = pat == PAT_FRAME ? frame_pixel(x, y) : solid[pat];
}
