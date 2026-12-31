/* 整机行为测试：真的 app.c 跑在假板子上。app.c 只在上电初始化，所以每个场景单独一个进程。 */
#include "fake_bsp.h"
#include "app.h"
#include "text.h"
#include "input.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static unsigned loops = 40;                 /* 每毫秒主循环圈数 */
static void run(unsigned ms) {
    while (ms--) { fake.ms++; for (unsigned i = 0; i < loops; i++) app_step(); }
}
static void frame(const char *s) {
    char f[300];
    snprintf(f, sizeof f, "@%s*%02X\n", s, crc8(s, strlen(s)));
    fake_feed(f);
}
static unsigned seq;
static void state(unsigned pos, const char *st) {
    char s[80];
    snprintf(s, sizeof s, "S,%u,3,%u,9000,%s,ALL", seq++ & 255, pos, st);
    frame(s);
}
static void boot(void) { fake_reset(); bsp_init(); app_init(); }
static void plug(void) { boot(); fake.configured = fake.dtr = true; run(800); }
static void play(unsigned ms) { for (unsigned i = 0; i < ms; i += 10) { state(i * 75 / 1000, "PLAY"); run(10); } }
static bool dashes(void) { uint8_t d[8]; memset(d, 1, 8); return !memcmp(fake.seg, d, 8); }
static bool dark(void) { return !fake.lamp[0] && !fake.lamp[1] && !fake.lamp[2] && !fake.lamp[3]; }
static unsigned sent(const char *what) {
    unsigned n = 0;
    for (const char *s = fake.tx; (s = strstr(s, what)); s++) n++;
    return n;
}
/* 屏上某行是否正好是这句话（居中、指定颜色）。 */
static bool shows(unsigned y0, const char *s, uint16_t color) {
    layout_t l; uint16_t px[SCREEN_W];
    text_layout(&l, s, (SCREEN_W - (int)text_width(s)) / 2);
    while (glyph_take_missing()) {}
    for (unsigned y = 0; y < 16; y++) {
        for (unsigned x = 0; x < SCREEN_W; x++) px[x] = COL_BG;
        text_row(&l, y, color, px);
        if (memcmp(px, fake.fb[y0 + y], sizeof px)) return false;
    }
    return true;
}

static void power_sequence(void) {
    boot();
    run(3000);                               /* 没插主机：显示不得上电 */
    assert(fake.power_ons == 0 && fake.backlight == 0 && dark() && fake.feeds >= 29);
    fake.configured = true;
    run(50); assert(fake.disp == BSP_DISP_RAMP && fake.digits_inits == 0 && fake.lcd_inits == 0);
    run(100); assert(fake.digits_inits == 1 && fake.lcd_inits == 1 && dashes() && !fake.backlight);
    for (unsigned i = 0; i < 700 && !fake.backlight; i++) run(1);
    assert(fake.backlight == APP_BACKLIGHT && fake.bands == BANDS);   /* 首帧画完才开背光 */
    assert(shows(14, "KCD-01", COL_TITLE) && shows(42, "WAITING FOR HOST", COL_STATUS));
    fake.dtr = true; run(100); assert(shows(42, "HOST OPEN, NO STATUS", COL_STATUS));
}
static void playback(void) {
    plug();
    frame("L,0,48454C4C4F"); play(300);
    assert(fake.lamp[BSP_LAMP_PLAY] && !dashes() && shows(14, "HELLO", COL_SUB) && shows(42, "", COL_MAIN));
    frame("L,1,E9B3A5"); frame("L,2,414243"); play(200);
    assert(shows(14, "HELLO", COL_SUB) && shows(42, "鳥", COL_MAIN));
    /* 换一句歌词只重画第二行那三块，曲名、进度条和背光不动 */
    state(1000, "PAUSE"); run(100);
    unsigned b = fake.bands; frame("L,1,E8A9A9"); run(100);
    assert(fake.bands - b == 3 && shows(42, "詩", COL_MAIN) && fake.backlight && fake.lcd_inits == 1);
    fake.keys = BSP_KEY_SCREEN; run(30); fake.keys = 0; run(60); assert(shows(14, "LYRICS", COL_NOTE));
    frame("A,0,OK"); play(1300); assert(shows(14, "詩", COL_MAIN) && shows(42, "ABC", COL_SUB));
    state(4500, "PAUSE"); run(100);
    assert(fake.fb[75][141] == COL_BAR && fake.fb[75][142] == COL_BG && fake.fb[72][0] == COL_BG);
}
static void host_dies(void) {
    plug(); play(500);
    run(1400); assert(!dashes());
    run(200); assert(dashes() && dark() && shows(42, "HOST NOT RESPONDING", COL_WARN));
    play(100); assert(!dashes() && fake.lamp[BSP_LAMP_PLAY]);
    fake.dtr = false; run(2); assert(dashes() && dark());        /* 关端口立即失效，不等超时 */
    run(200); assert(shows(42, "WAITING FOR HOST", COL_STATUS));
    fake.dtr = true; run(100); assert(dashes() && shows(42, "HOST OPEN, NO STATUS", COL_STATUS));
}
static void suspend(void) {
    plug(); frame("L,0,4F4C44"); play(300);
    fake.suspended = true; run(2);
    assert(fake.disp == BSP_DISP_OFF && !fake.backlight && dark());
    unsigned f = fake.feeds; run(5000); assert(fake.feeds - f >= 45 && fake.power_ons == 1);
    fake.suspended = false; run(900);
    assert(fake.power_ons == 2 && fake.lcd_inits == 2 && fake.digits_inits == 2 && dashes());
    assert(shows(14, "KCD-01", COL_TITLE) && fake.backlight);    /* 旧曲名不得重现 */
    fake.configured = false; run(5); assert(fake.disp == BSP_DISP_OFF && dark());
}
static void ghost_keys(void) {
    plug(); fake.dtr = false; run(20);
    fake.keys = BSP_KEY_PLAY; run(100); fake.keys = 0; run(30);
    fake.enc += 20; run(20);
    assert(shows(42, "WAITING FOR HOST", COL_STATUS));           /* 不发送，也不误报“未发出” */
    fake.keys = BSP_KEY_CUE; run(50);
    size_t before = fake.tx_len;
    fake.dtr = true; run(2000); fake.keys = 0; run(50);          /* 按住跨越重连，松手也不算 */
    assert(fake.tx_len == before);
    fake.keys = BSP_KEY_CUE; run(50); fake.keys = 0; run(50);
    assert(sent("@K,") == 1 && sent("@K,0,CUE*") == 1);
    fake.enc -= 2; run(5); assert(sent("@K,1,PREV*") == 1);
    fake.tx_full = true; fake.enc += 2; run(5); fake.tx_full = false;
    play(100); assert(shows(14, "KEY NOT SENT", COL_NOTE));
    fake.enc += 2; run(5); assert(sent("@K,2,NEXT*") == 1);      /* 未发出的不占序号 */
}
static void bad_data(void) {
    plug(); play(100);
    for (int i = 0; i < 300; i++) { fake_feed("@S,1,1,1,1,PLAY,ALL*00\n@@\xff\x01garbage"); run(10); }
    assert(dashes() && dark() && shows(42, "BAD DATA FROM HOST", COL_WARN));
    play(100); assert(!dashes());
}
static void display_locked(void) {
    plug(); play(100);
    fake.inject_lock = true; run(300);
    assert(!fake.backlight && fake.lamp[BSP_LAMP_A] != fake.lamp[BSP_LAMP_B]);
    unsigned f = fake.feeds; size_t n = fake.tx_len;
    fake.keys = BSP_KEY_PLAY; run(100); fake.keys = 0; run(2000);
    assert(fake.tx_len > n && fake.feeds - f >= 18);             /* 按键、USB、喂狗照旧 */
    frame("Q,5"); run(5); assert(sent("@I,5,") == 1 && sent(",V33_LOW,HSE*") == 1);
}
static void lcd_stuck(void) {
    plug(); play(100);
    fake.dma_stuck = true; unsigned f = fake.feeds;
    fake.keys = BSP_KEY_SCREEN; run(30); fake.keys = 0;
    for (int i = 0; i < 40; i++) play(100);
    assert(!fake.backlight && fake.lcd_inits == 1 + LCD_RETRY && fake.feeds - f >= 38);
    assert(!dashes() && fake.lamp[BSP_LAMP_PLAY]);               /* 数码管不受影响 */
    fake.dma_stuck = false; fake.suspended = true; run(10); fake.suspended = false; run(900);
    assert(fake.backlight);                                      /* 重新上电后恢复 */
}
static void lcd_recovers(void) {
    plug(); play(100);
    fake.dma_stuck = true; fake.keys = BSP_KEY_SCREEN; run(150); fake.dma_stuck = false; fake.keys = 0;
    frame("A,0,OK");
    for (int i = 0; i < 12; i++) play(100);
    assert(fake.lcd_inits == 2 && fake.backlight && shows(14, "TRACK 03", COL_SUB));
}
static void info(void) {
    boot(); fake.reset = 1u << 29 | 1u << 26; fake.configured = fake.dtr = true; run(1000);
    frame("Q,250"); run(5);
    assert(sent("@I,250,IWDG,1,1,0,0,0,0,NONE,HSE*") == 1 && fake.wdg_ms == WDG_TIMEOUT_MS);
}
static void glyphs(void) {
    plug(); fake.tx_len = 0; fake.tx[0] = 0;
    frame("L,0,F09F8C99E9B3A5"); play(100);                      /* 🌙 缺字，鳥 内置 */
    assert(sent("@R,01F319*") == 1 && sent("@R,") == 1);
    play(2500); assert(sent("@R,") == 3 || sent("@R,") == 4);    /* 每秒重问一次 */
    char g[90] = "G,01F319,"; memset(g + 9, 'F', 64);
    frame(g); play(100);
    unsigned y = 14, x = (SCREEN_W - 32) / 2;
    assert(fake.fb[y][x] == COL_SUB && fake.fb[y + 15][x + 15] == COL_SUB);
    unsigned n = sent("@R,"); play(3000); assert(sent("@R,") == n);
    frame("L,0,E9BE98"); play(100); assert(sent("@R,009F98*") == 1); n = sent("@R,");
    /* 旧主机从不回答：总数有上限 */
    for (int i = 0; i < 40; i++) { char l[20]; snprintf(l, sizeof l, "L,0,E9%02X%02X", 0x80 + i, 0x81); frame(l); play(1200); }
    assert(sent("@R,") <= n + GLYPH_GIVE_UP);
}
static void scrolling(void) {                /* 长曲名滚动时按键与 USB 照常 */
    plug(); loops = 2;
    char l[200] = "L,0,"; for (int i = 0; i < 30; i++) strcat(l, "E9B3A5");
    frame(l); unsigned got = 0;
    for (int i = 0; i < 80; i++) {
        play(50); fake.keys = BSP_KEY_PLAY; uint32_t t0 = fake.ms;
        while (sent("PLAY_PAUSE*") == got) { run(1); assert(fake.ms - t0 <= DEBOUNCE_MS + 1); }
        got++; fake.keys = 0; run(20);
        assert(fake.rx_head == fake.rx_tail && fake.lamp[BSP_LAMP_PLAY]);
    }
    assert(fake.bands > 300);
}
static void wdg_needs_clock(void) {
    plug(); unsigned f = fake.feeds;
    for (int i = 0; i < 100000; i++) app_step();                 /* 毫秒节拍停了 */
    assert(fake.feeds == f);
}
static void latency(void) {                  /* 整屏重画期间按键照样按时发出 */
    plug(); loops = 1; fake.dma_ms = 20;
    for (int i = 0; i < 20; i++) {
        fake.keys = BSP_KEY_SCREEN; uint32_t t0 = fake.ms; unsigned n = sent(",TEXT*");
        while (sent(",TEXT*") == n) { run(1); assert(fake.ms - t0 <= DEBOUNCE_MS + 1); }
        fake.keys = 0; run(40);
    }
}
static void stress(void) {                   /* 随机拔插、挂起、坏帧、按键，靠假板子内的断言抓违约 */
    boot(); uint32_t r = 99; unsigned f = 0;
    for (int i = 0; i < 60000; i++) {
        r ^= r << 13; r ^= r >> 17; r ^= r << 5;
        if (r % 997 == 0) fake.configured = !fake.configured;
        if (r % 991 == 0) fake.suspended = !fake.suspended;
        if (r % 499 == 0) fake.dtr = !fake.dtr;
        if (r % 4999 == 0) fake.dma_stuck = !fake.dma_stuck;
        if (r % 97 == 0) fake.keys = (uint8_t)(r >> 8 & 63);
        if (r % 53 == 0) fake.enc = (uint16_t)(fake.enc + (r >> 8) % 9 - 4);
        if (r % 11 == 0) state(r % 9000, r & 4096 ? "PLAY" : "PAUSE");
        if (r % 101 == 0) fake_feed("@S,1,1\x80");
        if (r % 211 == 0) frame(r & 8192 ? "L,1,E9B3A5E9B3A6" : "L,1,");
        if (fake.tx_len > 60000) fake.tx_len = 0;
        loops = 1 + (r >> 20) % 8; run(1);
        if (i % 1000 == 999) { assert(fake.feeds >= f + 9); f = fake.feeds; }
        assert(fake.configured && !fake.suspended ? 1 : (run(1), fake.disp != BSP_DISP_ON && dark()));
    }
}

int main(void) {
#define T(f) {#f, f}
    static const struct { const char *name; void (*fn)(void); } all[] = {
        T(power_sequence), T(playback), T(host_dies), T(suspend), T(ghost_keys), T(bad_data),
        T(display_locked), T(lcd_stuck), T(lcd_recovers), T(info), T(glyphs), T(scrolling), T(wdg_needs_clock), T(latency), T(stress)};
    int failed = 0;
    for (size_t i = 0; i < sizeof all / sizeof *all; i++) {
        fflush(stdout);
        pid_t c = fork();
        if (!c) { all[i].fn(); _exit(0); }
        int st; waitpid(c, &st, 0);
        printf("%s %s\n", st ? "FAIL" : "ok", all[i].name);
        failed += st != 0;
    }
    return failed != 0;
}
