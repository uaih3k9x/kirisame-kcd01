#include "proto.h"
#include "input.h"
#include "text.h"
#include "view.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void old_reset(void); int old_rx(unsigned char, unsigned);
unsigned old_key(int, unsigned, char *); void old_get(unsigned[8], const char *[3]);

static panel_t p;
static bool feed(const char *s, uint32_t t) {
    bool good = false;
    while (*s) good |= panel_rx(&p, (uint8_t)*s++, t);
    return good;
}
static bool host(const char *s, uint32_t t) {
    char b[512];
    snprintf(b, sizeof b, "@%s*%02X\n", s, crc8(s, strlen(s)));
    return feed(b, t);
}

static void v1(void) {              /* 旧固件 test.c 的协议断言 */
    panel_init(&p);
    assert(crc8("123456789", 9) == 0xf4);
    assert(!panel_online(&p, 0));
    assert(host("S,255,99,449998,449999,PLAY,RND", UINT32_MAX - 99));
    assert(p.player.seq == 255 && p.player.state == ST_PLAY && p.player.mode == MD_RND);
    assert(panel_online(&p, 1399) && !panel_online(&p, 1400));
    static const char *const bad[] = {
        "S,256,1,1,1,STOP,ALL", "S,1,100,1,1,STOP,ALL", "S,1,1,1,450000,STOP,ALL",
        "S,1,1,1,-1,STOP,ALL", "S,1,1,1,1,XX,ALL", "S,1,1,1,1,PLAY,ALL,", "S,1,1,1,1,PLAY,",
        "L,1,EDA080", "L,1,F0808080", "L,1,80", "L,1,ab", "L,1,00", "L,1,E9B3", "L,1,1", "L,3,41",
        "D,1,C", "D,1", "D,256,A", "Q", "Q,", "Q,1,2", "Q,256", "", ",", "S", "SS,1,1", "Z,1,1",
        "G,41,00", "G,9CE5,00", "G,110000,", "G,,", "G,9ce5,", "G,1234567,"};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) assert(!host(bad[i], 0));
    assert(p.bad == sizeof bad / sizeof *bad && !p.query && !p.glyph_cp);
    assert(!feed("@S,1,1,1,1,PLAY,ONE*GG\n", 0) && !feed("@broken", 0));
    assert(p.player.seq == 255 && p.player.pos == 449998);
    assert(host("L,1,E9B3A5", 5) && !strcmp(p.line[1], "鳥"));
    assert(host("L,1,", 6) && !*p.line[1]);
    char row[300] = "L,0,";
    memset(row + 4, '4', 260); row[264] = 0;
    assert(!host(row, 0));
    row[186] = 0; assert(!host(row, 0));
    row[184] = 0; assert(host(row, 0) && strlen(p.line[0]) == 90);
    char a[MAX_KEY_FRAME], b[MAX_KEY_FRAME];
    old_reset();
    for (int i = 0; i < 256; i++) {
        size_t n = panel_key(&p, i % ACTION_COUNT, i, a);
        assert(n == old_key(i % ACTION_COUNT, i, b) && !strcmp(a, b));
    }
    assert(p.next_key == 0);
    assert(host("A,254,OK", 256) && p.ack == PENDING);
    assert(host("A,255,ERR", 257) && p.ack == REJECTED);
    panel_key(&p, TEXT, 300, a);
    assert(host("A,0,OK", 799) && p.ack == ACCEPTED);
    panel_key(&p, PREV, 800, a);
    assert(host("A,1,OK", 1300) && p.ack == TIMED_OUT);
}

static void order(void) {
    char s[64];
    panel_init(&p);
    assert(host("S,100,1,500,900,PLAY,ALL", 0));
    assert(!host("S,100,1,500,900,PLAY,ALL", 1000) && p.stale == 1);      /* 重复不续命 */
    assert(!panel_online(&p, 1500));
    panel_tick(&p, 1500);
    assert(!host("S,100,1,500,900,PLAY,ALL", 1600) && !panel_online(&p, 1600));
    assert(host("S,102,1,520,900,PLAY,ALL", 1700));                       /* 丢一帧可以 */
    assert(!host("S,101,1,510,900,PLAY,ALL", 1701) && p.player.pos == 520);
    assert(!host("S,99,1,490,900,PLAY,ALL", 1702) && p.player.pos == 520);
    for (int i = 0; i < 2; i++) {                                         /* 主机重启，序号归零 */
        snprintf(s, sizeof s, "S,%d,2,%d,900,PLAY,ALL", i, i);
        assert(!host(s, 1710 + i));
    }
    assert(host("S,2,2,2,900,PLAY,ALL", 1712) && p.player.track == 2);
    assert(p.bad == 0);
    /* 毫秒计数回绕后旧状态不得复活 */
    panel_init(&p);
    assert(host("S,1,1,1,9,PLAY,ALL", 10));
    panel_tick(&p, 5000);
    assert(!panel_online(&p, 10) && !panel_online(&p, 500));
    /* 重置链路 */
    assert(host("S,9,1,1,9,PLAY,ALL", 6000) && host("L,0,41", 6000) && host("D,1,B", 6000));
    assert(p.drive == DRV_B && host("Q,7", 6000) && p.query && p.query_seq == 7);
    panel_link_reset(&p);
    assert(!panel_online(&p, 6000) && !*p.line[0] && !p.drive && !p.query);
    assert(host("S,9,1,1,9,PLAY,ALL", 6001));
    snprintf(s, sizeof s, "D,2,NONE"); assert(host(s, 0) && p.drive == DRV_UNKNOWN);
    char g[90] = "G,1F319,";
    for (int i = 0; i < 32; i++) snprintf(g + 8 + 2 * i, 3, "%02X", (unsigned)i * 7);
    assert(host(g, 0) && p.glyph_cp == 0x1f319 && p.glyph[31] == 217);
}

static uint32_t rng = 0x12345678;
static uint32_t rnd(uint32_t n) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng % n; }

static void check(void) {
    assert(p.used <= sizeof p.rx && p.player.track <= 99 && p.player.pos <= 449999 && p.player.total <= 449999);
    assert(p.player.state <= ST_EMPTY && p.player.mode <= MD_RND && p.drive <= DRV_B);
    for (int i = 0; i < 3; i++) assert(memchr(p.line[i], 0, sizeof p.line[i]));
}
/* 一：纯随机字节。二：改坏合法帧。三：改坏后重算 CRC，直达字段解析。
 * 每条都把结果送进排版和界面，确认畸形文字不会越界。 */
static void fuzz(void) {
    static const char *const seed[] = {
        "S,12,5,1234,56789,PLAY,ALL", "S,255,99,449999,449999,EMPTY,RND", "A,3,OK", "A,200,ERR",
        "L,0,E9B3A5E381AEE8A9A9F09F8C99", "L,2,", "D,4,A", "Q,9",
        "G,9CE5,000102030405060708090A0B0C0D0E0F101112131415161718191A1B1C1D1E1F"};
    panel_init(&p);
    view_t v; view_init(&v);
    scene_t sc; static layout_t lay; uint16_t px[SCREEN_W];
    for (uint32_t i = 0; i < 400000; i++) {
        char s[260];
        uint32_t kind = rnd(4), n;
        if (kind == 0) {
            n = rnd(220);
            for (uint32_t k = 0; k < n; k++) panel_rx(&p, (uint8_t)rnd(256), i);
        } else {
            strcpy(s, seed[rnd(sizeof seed / sizeof *seed)]);
            n = (uint32_t)strlen(s);
            for (uint32_t k = rnd(4); k--;) {
                uint32_t at = rnd(n);
                switch (rnd(4)) {
                case 0: s[at] = (char)(32 + rnd(95)); break;
                case 1: s[at] = "0123456789ABCDEF,"[rnd(17)]; break;
                case 2: if (n > 1) { memmove(s + at, s + at + 1, n - at); n--; } break;
                case 3: if (n < 200) { memmove(s + at + 1, s + at, n - at + 1); n++; s[at] = ','; } break;
                }
            }
            char f[300];
            int len = snprintf(f, sizeof f, "@%s*%02X\n", s, (unsigned)(uint8_t)(crc8(s, n) + (kind == 1 && rnd(2))));
            if (kind == 2) len = (int)rnd((uint32_t)len) + 1;
            for (int k = 0; k < len; k++) panel_rx(&p, (uint8_t)f[k], i);
        }
        check();
        if (p.glyph_cp) { glyph_cache_put(p.glyph_cp, p.glyph); p.glyph_cp = 0; }
        p.query = false;
        if (i % 16 == 0) {
            panel_tick(&p, i);
            view_scene(&v, &p, LINK_OPEN, false, i, &sc);
            assert(sc.bar <= SCREEN_W);
            text_layout(&lay, sc.row[i / 16 & 1].s, sc.row[i / 16 & 1].x);
            for (unsigned y = 0; y < GLYPH_H; y++) text_row(&lay, y, 1, px);
            while (glyph_take_missing()) {}
        }
    }
    assert(p.good > 1000 && p.bad > 1000);
    printf("  fuzz good=%u bad=%u stale=%u\n", p.good, p.bad, p.stale);
}

/* 同一字节流喂给新旧实现。S 序号保持递增，除 v1 之外的帧型不出现。 */
static void differential(void) {
    panel_init(&p); old_reset();
    unsigned seq = 0;
    for (uint32_t i = 0; i < 200000; i++) {
        char s[240];
        switch (rnd(3)) {
        case 0: snprintf(s, sizeof s, "S,%u,%u,%u,%u,%s,%s", seq = (seq + 1) & 255, rnd(120), rnd(500000), rnd(500000),
                         ((const char *[]){"PLAY","PAUSE","CUE","STOP","EMPTY","X"})[rnd(6)],
                         ((const char *[]){"ALL","ONE","RND"})[rnd(3)]); break;
        case 1: { int n = snprintf(s, sizeof s, "L,%u,", rnd(4)); uint32_t k = rnd(12);
                  while (k--) n += snprintf(s + n, sizeof s - (size_t)n, "%s", ((const char *[]){"41","E9B3A5","F09F8C99","00","C0","80"})[rnd(12) % 6 * (rnd(5) == 0)]); break; }
        case 2: snprintf(s, sizeof s, "A,%u,%s", rnd(260), rnd(2) ? "OK" : "ERR"); break;
        }
        char f[260];
        int len = snprintf(f, sizeof f, "@%s*%02X\n", s, crc8(s, strlen(s)));
        if (rnd(8) == 0) f[rnd((uint32_t)len)] = (char)(33 + rnd(30));
        for (int k = 0; k < len; k++) assert(panel_rx(&p, (uint8_t)f[k], i) == (bool)old_rx((uint8_t)f[k], i) || p.stale);
        if (p.stale) { panel_init(&p); old_reset(); continue; }
        unsigned o[8]; const char *l[3];
        old_get(o, l);
        assert(o[0] == p.player.pos && o[1] == p.player.total && o[2] == p.player.seq && o[3] == p.player.track);
        assert(o[4] == p.player.state && o[5] == p.player.mode && o[6] == p.good && o[7] == p.bad);
        for (int k = 0; k < 3; k++) assert(!strcmp(l[k], p.line[k]));
    }
}

static input_t in;
static enum action seen[64];
static unsigned nseen;
static uint32_t t;
static void hold(uint8_t keys, unsigned ms) {
    while (ms--) {
        enum action out[INPUT_MAX];
        unsigned n = input_tick(&in, keys, 0, t++, out);
        for (unsigned i = 0; i < n; i++) { assert(nseen < 64); seen[nseen++] = out[i]; }
    }
}
static void turn(uint8_t keys, int enc) {
    enum action out[INPUT_MAX];
    unsigned n = input_tick(&in, keys, enc, t++, out);
    for (unsigned i = 0; i < n; i++) seen[nseen++] = out[i];
}
#define EXPECT(...) do { enum action e[] = {__VA_ARGS__}; \
    assert(nseen == sizeof e / sizeof *e && !memcmp(seen, e, sizeof e)); nseen = 0; } while (0)
#define NOTHING() do { assert(nseen == 0); } while (0)

static void keys(void) {
    input_init(&in); t = UINT32_MAX - 400;                         /* 跨回绕 */
    hold(IN_PLAY, 14); hold(0, 20); NOTHING();
    for (int i = 0; i < 40; i++) hold(i & 1 ? IN_PLAY : 0, 7);     /* 抖动 */
    NOTHING();
    hold(IN_PLAY, 15); EXPECT(PLAY_PAUSE); hold(IN_PLAY, 2000); hold(0, 20); NOTHING();
    hold(IN_CUE, 700); NOTHING(); hold(0, 20); EXPECT(CUE);
    hold(IN_CUE, 764); NOTHING(); hold(IN_CUE, 1); EXPECT(STOP); hold(IN_CUE, 3000); hold(0, 20); NOTHING();
    hold(IN_MODE, 100); hold(0, 20); EXPECT(MODE);
    hold(IN_MODE, 900); EXPECT(DRIVE); hold(0, 20); NOTHING();
    hold(IN_TIME, 20); hold(0, 20); hold(IN_TEXT, 20); hold(0, 20); EXPECT(TIME, TEXT);
    turn(0, 1); NOTHING(); turn(0, 1); EXPECT(NEXT);
    turn(0, -2); EXPECT(PREV); turn(0, 5); EXPECT(NEXT, NEXT); turn(0, 1); EXPECT(NEXT);
    turn(0, 1); hold(0, 201); turn(0, 1); NOTHING(); hold(0, 201);  /* 半格残余清掉 */
    turn(0, 1); turn(0, -1); NOTHING();
    turn(0, 30); assert(nseen == 8); turn(0, 0); assert(nseen == 15); nseen = 0;
    hold(IN_PUSH, 20); hold(0, 20); EXPECT(SET_CUE);
    /* 按住满 380 ms（从消抖完成算起）再转才逐帧，松手不设 CUE */
    hold(IN_PUSH, 15 + FRAME_HOLD_MS); turn(IN_PUSH, 2); turn(IN_PUSH, -2); hold(0, 20); EXPECT(FRAME_PLUS, FRAME_MINUS);
    /* 差一毫秒：转动被吞掉，不跳曲、不逐帧，松手也不设 CUE */
    hold(IN_PUSH, 15 + FRAME_HOLD_MS - 2); turn(IN_PUSH, 2); NOTHING(); hold(0, 20); NOTHING();
    /* 早转之后继续按住，满时再转照常逐帧，之前吞掉的不补发 */
    hold(IN_PUSH, 30); turn(IN_PUSH, 6); hold(IN_PUSH, 500); NOTHING(); turn(IN_PUSH, 2); hold(0, 20); EXPECT(FRAME_PLUS);
    /* 按下还在消抖时就转：不误跳曲，也不设 CUE */
    hold(IN_PUSH, 5); turn(IN_PUSH, 2); hold(IN_PUSH, 100); hold(0, 20); NOTHING();
    /* 按压带出的半格抖动不算转动 */
    hold(IN_PUSH, 30); turn(IN_PUSH, 1); hold(IN_PUSH, 50); hold(0, 20); EXPECT(SET_CUE); hold(0, 201);
    /* 只按不转，按多久都是 SET_CUE；松开后转动恢复选曲 */
    hold(IN_PUSH, 2000); hold(0, 20); EXPECT(SET_CUE); turn(0, 2); EXPECT(NEXT);
    /* 跨重连按住的旋钮，转动一律不算 */
    input_mute_held(&in, IN_PUSH); hold(IN_PUSH, 1000); turn(IN_PUSH, 2); hold(0, 30); NOTHING();
    hold(IN_CUE, 400); input_mute_held(&in, IN_CUE); hold(IN_CUE, 1000); hold(0, 30); NOTHING();
    hold(IN_CUE, 30); hold(0, 30); EXPECT(CUE);
    input_mute_held(&in, IN_PLAY); hold(IN_PLAY, 100); hold(0, 30); NOTHING();
    hold(IN_PLAY, 30); EXPECT(PLAY_PAUSE); hold(0, 30);
    hold(63, 15); assert(nseen == 3); hold(63, 750); assert(nseen == 5);
}

static void times(void) {
    static const char hexd[] = "0123456789";
    static const uint8_t font[] = {0x7e,0x30,0x6d,0x79,0x33,0x5b,0x5f,0x70,0x7f,0x7b};
    struct { uint32_t pos, total; bool rem; uint8_t track; const char *want; } c[] = {
        {0, 100, false, 1, "01000000"}, {74, 100, false, 1, "01000074"}, {75, 100, false, 9, "09000100"},
        {4500, 9000, false, 12, "12010000"}, {4499, 9000, false, 12, "12005974"},
        {449999, 449999, false, 99, "99995974"}, {1, 4500, true, 3, "03005974"},
        {4500, 4500, true, 3, "03000000"}, {5000, 4500, true, 3, "03000000"}, {0, 0, true, 0, "00000000"}};
    for (size_t i = 0; i < sizeof c / sizeof *c; i++) {
        player_t q = {.pos = c[i].pos, .total = c[i].total, .track = c[i].track};
        uint8_t s[8];
        digits_time(&q, c[i].rem, s);
        for (int k = 0; k < 8; k++) {
            assert((s[k] & 127) == font[strchr(hexd, c[i].want[k]) - hexd]);
            assert(!(s[k] & 128) == !(k == 3 || k == 5 || (k == 1 && c[i].rem)));
        }
    }
}

static void views(void) {
    view_t v; scene_t s;
    uint8_t dash[8]; digits_blank(dash);
    view_init(&v); panel_init(&p);
#define SHOW(link, now) view_scene(&v, &p, link, false, now, &s)
#define DARKLAMPS() assert(!s.cue && !s.play && !s.a && !s.b && !memcmp(s.seg, dash, 8))
    SHOW(LINK_USB_OFF, 0); assert(s.ui == UI_DARK); DARKLAMPS();
    SHOW(LINK_CLOSED, 0); assert(s.ui == UI_NO_HOST && !strcmp(s.row[1].s, "WAITING FOR HOST")); DARKLAMPS();
    SHOW(LINK_OPEN, 0); assert(s.ui == UI_NO_DATA); DARKLAMPS();
    feed("@S,1,1,1,1,PLAY,ALL*00\n", 10);
    SHOW(LINK_OPEN, 10); assert(s.ui == UI_BAD_DATA && s.row[1].color == COL_WARN); DARKLAMPS();
    panel_tick(&p, 1600); SHOW(LINK_OPEN, 1600); assert(s.ui == UI_NO_DATA);
    host("L,0,4142", 1600); host("D,0,A", 1600); host("S,1,7,4500,9000,PLAY,ALL", 1600);
    SHOW(LINK_OPEN, 1601);
    assert(s.ui == UI_LIVE && s.play && !s.cue && s.a && !s.b && s.bar == 142);
    assert(!strcmp(s.row[0].s, "AB") && s.row[0].color == COL_SUB && !*s.row[1].s);   /* 无歌词留空 */
    host("L,1,43", 1602); host("L,2,44", 1602); SHOW(LINK_OPEN, 1603);
    assert(!strcmp(s.row[0].s, "AB") && !strcmp(s.row[1].s, "C") && s.row[1].color == COL_MAIN);
    v.two_lines = true; SHOW(LINK_OPEN, 1604);
    assert(!strcmp(s.row[0].s, "C") && s.row[0].color == COL_MAIN && !strcmp(s.row[1].s, "D") && s.row[1].color == COL_SUB);
    host("L,1,", 1605); SHOW(LINK_OPEN, 1605); assert(!*s.row[0].s && !strcmp(s.row[1].s, "D"));   /* 前奏 */
    host("L,2,", 1606); SHOW(LINK_OPEN, 1606); assert(!strcmp(s.row[0].s, "AB") && !*s.row[1].s);  /* 整首无歌词 */
    host("L,0,", 1607); SHOW(LINK_OPEN, 1607); assert(!strcmp(s.row[0].s, "TRACK 07"));
    host("L,0,4142", 1608); host("L,1,43", 1608); host("L,2,44", 1608); v.two_lines = false;
    host("S,2,7,4500,9000,PLAY,ONE", 1700); SHOW(LINK_OPEN, 1700); assert(!strcmp(s.row[0].s, "REPEAT ONE"));
    host("D,1,B", 1800); SHOW(LINK_OPEN, 1800); assert(!strcmp(s.row[0].s, "DRIVE B") && s.b && !s.a);
    SHOW(LINK_OPEN, 1800 + NOTE_MS); assert(!strcmp(s.row[0].s, "AB") && !strcmp(s.row[1].s, "C"));
    /* 超时：播放灯、时间、进度条一起消失 */
    SHOW(LINK_OPEN, 3199); assert(s.ui == UI_LIVE && s.play);
    SHOW(LINK_OPEN, 3200); assert(s.ui == UI_LOST && !s.bar && !strcmp(s.row[1].s, "HOST NOT RESPONDING")); DARKLAMPS();
    host("S,2,7,4500,9000,PLAY,ONE", 3300);
    SHOW(LINK_OPEN, 3300); assert(s.ui == UI_STALE && !strcmp(s.row[1].s, "OLD DATA FROM HOST")); DARKLAMPS();
    panel_tick(&p, 4900); SHOW(LINK_OPEN, 4900); assert(s.ui == UI_LOST);
    host("S,3,7,4500,9000,PAUSE,ONE", 14000);
    SHOW(LINK_OPEN, 14000); assert(s.play && !v.note); SHOW(LINK_OPEN, 14700); assert(!s.play && s.ui == UI_LIVE);
    host("S,4,7,0,9000,CUE,ONE", 14800); SHOW(LINK_OPEN, 14800); assert(s.cue && !s.play && s.bar == 0);
    host("S,5,0,0,0,EMPTY,ONE", 14900); SHOW(LINK_OPEN, 14900); assert(s.ui == UI_EMPTY && !s.cue && !memcmp(s.seg, dash, 8));
    host("L,0,", 14900); SHOW(LINK_OPEN, 14900); assert(!strcmp(s.row[0].s, "NO DISC"));
    char k[MAX_KEY_FRAME];
    const char *want[] = {"CUE SET", "NOT AVAILABLE", "NO REPLY"};
    for (int i = 0; i < 3; i++) {
        char a[16];
        uint32_t now = 20000 + 2000 * (uint32_t)i;
        panel_key(&p, SET_CUE, now, k); SHOW(LINK_OPEN, now); assert(!v.note);
        snprintf(a, sizeof a, "A,%d,%s", i, i ? "ERR" : "OK");
        if (i < 2) host(a, now + 9); else panel_tick(&p, now + 500);
        SHOW(LINK_OPEN, now + 500); assert(!strcmp(s.row[0].s, want[i]));
    }
    view_scene(&v, &p, LINK_OPEN, true, 30000, &s); assert(s.a != s.b);
    /* 长行：不播放不滚；播放时先停，再滚到尾，停住，回到开头。短行不动，两行各算各的 */
    view_init(&v); panel_init(&p);
    char l[200] = "L,1,"; for (int i = 0; i < 30; i++) strcat(l, "E698A5");
    host(l, 0); l[2] = '0'; host(l, 0); host("S,1,1,0,9000,PAUSE,ALL", 0);
    for (uint32_t i = 0; i < 1400; i++) SHOW(LINK_OPEN, i);
    assert(s.row[0].x == 4 && s.row[1].x == 4);
    const uint32_t travel = (480 - 276) * 1000 / SCROLL_PX_S + 1;
    for (uint32_t i = 0; i < 12000; i++) {
        char f[40]; snprintf(f, sizeof f, "S,%u,1,%u,9000,PLAY,ALL", (i / 10 + 2) & 255, i / 14);
        if (i % 10 == 0) host(f, 1400 + i);
        if (i == 3000) host("L,1,E698A5", 1400 + i);                  /* 换歌词不打断曲名滚动 */
        SHOW(LINK_OPEN, 1400 + i);
        if (i < SCROLL_HEAD_MS) assert(s.row[0].x == 4);
        if (i == SCROLL_HEAD_MS + 1000) assert(s.row[0].x <= 4 - 34 && s.row[1].x == s.row[0].x);
        if (i > 3000) assert(s.row[1].x == (SCREEN_W - 16) / 2);
        if (i > SCROLL_HEAD_MS + travel && i < SCROLL_HEAD_MS + travel + SCROLL_TAIL_MS - 5) assert(s.row[0].x == 4 - (480 - 276));
        if (i == SCROLL_HEAD_MS + travel + SCROLL_TAIL_MS + 5) assert(s.row[0].x == 4);
    }
}

int main(void) {
#define RUN(f) f(); puts("ok " #f)
    RUN(v1); RUN(order); RUN(keys); RUN(times); RUN(views); RUN(differential); RUN(fuzz);
}
