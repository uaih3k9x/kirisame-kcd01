/* 让真实 app.c 跑在假板子上，把假屏显存以原始 RGB565 写到标准输出。 */
#include "fake_bsp.h"
#include "app.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static void run(unsigned ms) { while (ms--) { fake.ms++; for (int i = 0; i < 40; i++) app_step(); } }
static void frame(const char *s) { char f[300]; assert(frame_build(f, sizeof f, s)); fake_feed(f); }
static void line(int row, const char *text) {
    char s[200]; int n = snprintf(s, sizeof s, "L,%d,", row);
    for (; *text; text++) n += snprintf(s + n, sizeof s - (size_t)n, "%02X", (unsigned char)*text);
    frame(s);
}
static void play(unsigned ms) {
    static unsigned seq;
    for (unsigned i = 0; i < ms; i += 10) {
        char s[60]; snprintf(s, sizeof s, "S,%u,7,%u,18000,PLAY,ALL", seq++ & 255, 6750 + i * 75 / 1000);
        frame(s); run(10);
    }
}
static void dump(void) { fwrite(fake.fb, sizeof fake.fb, 1, stdout); }
int main(void) {
    fake_reset(); app_init();
    fake.configured = fake.dtr = true; run(800);
    line(0, "夜航信号灯亮起 · 風が山から来る (Long Title Edition)");
    line(1, "风从山谷来"); line(2, "钢琴响起");
    play(700); dump();
    fake.keys = BSP_KEY_SCREEN; run(30); fake.keys = 0; frame("A,0,OK"); run(20);
    play(1400); dump();
    if (strstr(fake.tx, "@R,")) { fprintf(stderr, "示例含内置字库以外的字\n%s", strstr(fake.tx, "@R,")); return 1; }
    return 0;
}
