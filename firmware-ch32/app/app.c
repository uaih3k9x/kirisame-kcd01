#include "app.h"
#include "input.h"
#include "text.h"
#include <string.h>

static panel_t panel;
static input_t input;
static view_t view;
static uint32_t last_ms, tx_drops, lcd_faults, fed_at;
static uint16_t last_enc;
static usb_link_t link_;

/* ---- USB ---- */
static usb_link_t link_now(void) {
    if (!bsp_usb_configured()) return LINK_USB_OFF;
    if (bsp_usb_suspended()) return LINK_SUSPENDED;
    return bsp_usb_open() ? LINK_OPEN : LINK_CLOSED;
}

static bool transmit(const char *frame, size_t n) {
    if (n && link_ == LINK_OPEN && bsp_usb_write(frame, n) == n) return true;
    if (link_ == LINK_OPEN) tx_drops++;
    return false;
}

static struct { uint32_t cp, at; } asked[CELL_MAX];
static unsigned ask_next, unanswered;

static void link_update(void) {
    usb_link_t now = link_now();
    if (now == link_) return;
    link_ = now;
    /* 任何链路变化都作废旧状态：断开前的时间和曲名不能带到下一次连接。 */
    panel_link_reset(&panel);
    bsp_usb_flush_tx();
    input_mute_held(&input, bsp_keys_raw());
    memset(asked, 0, sizeof asked);
    unanswered = 0;
    view.live_seen = false;
}

static char *put_str(char *o, const char *s) { while (*s) *o++ = *s++; return o; }
static char *put_num(char *o, uint32_t v) {
    char t[10]; unsigned n = 0;
    do t[n++] = (char)('0' + v % 10); while (v /= 10);
    *o++ = ',';
    while (n) *o++ = t[--n];
    return o;
}

/* RCC_RSTSCKR 的标志位，参考手册 V2.5 第 3.4.10 节。其中 bit31 手册标为保留，
 * 低功耗复位的含义取自官方 ch32v30x_rcc.h 的 RCC_FLAG_LPWRRST。
 * 可能同时置多位，从最能说明问题的看起。 */
static const char *reset_name(uint32_t flags) {
    static const struct { uint32_t bit; const char *name; } t[] = {
        {1u << 29, "IWDG"}, {1u << 30, "WWDG"}, {1u << 31, "LOWPOWER"},
        {1u << 28, "SOFT"}, {1u << 27, "POWER"}, {1u << 26, "PIN"}};
    for (unsigned i = 0; i < sizeof t / sizeof *t; i++) if (flags & t[i].bit) return t[i].name;
    return "UNKNOWN";
}

static void send_info(uint32_t now) {
    static const char *const lock[] = {"NONE", "V33_LOW", "RESET_IN_RAMP"};
    static const char *const clk[] = {"HSE", "HSI", "RAW"};
    char s[MAX_INFO_FRAME], out[MAX_INFO_FRAME];
    char *o = put_num(put_str(s, "I"), panel.query_seq);
    *o++ = ','; o = put_str(o, reset_name(bsp_info().reset_flags));
    o = put_num(o, now / 1000);
    o = put_num(o, panel.good);
    o = put_num(o, panel.bad);
    o = put_num(o, panel.stale);
    o = put_num(o, tx_drops);
    o = put_num(o, lcd_faults);
    *o++ = ','; o = put_str(o, lock[bsp_disp_lock()]);
    *o++ = ','; o = put_str(o, clk[bsp_clock()]);
    *o = 0;
    transmit(out, frame_build(out, sizeof out, s));
}

static void receive(uint32_t now) {
    uint8_t buf[64];
    for (unsigned total = 0; total < RX_BUDGET;) {
        size_t n = bsp_usb_read(buf, sizeof buf);
        if (!n) return;
        total += (unsigned)n;
        if (link_ != LINK_OPEN) continue;       /* 端口关着时读到的都是残留 */
        for (size_t i = 0; i < n; i++) {
            panel_rx(&panel, buf[i], now);
            if (panel.query) { panel.query = false; send_info(now); }
            if (panel.glyph_cp) {
                glyph_cache_put(panel.glyph_cp, panel.glyph);
                panel.glyph_cp = 0;
                unanswered = 0;
            }
        }
    }
}

/* 缺字时向主机要字形。旧主机不认识 R 帧，连续无应答就停，直到重连。 */
static void request_glyph(uint32_t now) {
    uint32_t cp = glyph_take_missing();
    if (!cp || link_ != LINK_OPEN || unanswered >= GLYPH_GIVE_UP) return;
    for (unsigned i = 0; i < CELL_MAX; i++)
        if (asked[i].cp == cp && now - asked[i].at < GLYPH_RETRY_MS) return;
    char s[12], out[20];
    char *o = put_str(s, "R,");
    for (int shift = 20; shift >= 0; shift -= 4)
        *o++ = "0123456789ABCDEF"[(cp >> shift) & 15];
    *o = 0;
    if (!transmit(out, frame_build(out, sizeof out, s))) return;
    asked[ask_next].cp = cp;
    asked[ask_next].at = now;
    ask_next = (ask_next + 1) % CELL_MAX;
    unanswered++;
}

/* ---- 按键 ---- */
static void act(enum action a, uint32_t now) {
    if (a == TIME) view.remain = !view.remain;
    if (a == TEXT) {
        view.two_lines = !view.two_lines;
        view_note(&view, view.two_lines ? "LYRICS" : "TITLE", now);
    }
    if (link_ != LINK_OPEN) return;             /* 不排队，免得重连后冒出旧按键 */
    char frame[MAX_KEY_FRAME];
    panel_t *p = &panel;
    uint8_t seq = p->next_key;
    enum ack_status ack = p->ack;
    enum action last = p->last_action;
    uint32_t at = p->last_key_ms;
    if (transmit(frame, panel_key(p, a, now, frame))) return;
    p->next_key = seq; p->ack = ack; p->last_action = last; p->last_key_ms = at;
    view_note(&view, "KEY NOT SENT", now);
}

static void inputs(uint32_t now) {
    uint8_t raw = bsp_keys_raw();
    uint16_t enc = bsp_encoder();
    int step = (int16_t)(uint16_t)(enc - last_enc);
    last_enc = enc;
    /* 主循环偶尔晚到时按毫秒补跑。补跑只用同一份采样，上限小于消抖时间，
     * 单次毛刺不会因此被当成按下。 */
    uint32_t late = now - last_ms;
    if (late > DEBOUNCE_MS / 2) late = DEBOUNCE_MS / 2;
    last_ms = now;
    for (; late; late--) {
        enum action out[INPUT_MAX];
        unsigned n = input_tick(&input, raw, step, now, out);
        step = 0;
        for (unsigned i = 0; i < n; i++) act(out[i], now);
    }
}

/* ---- 显示供电与 LCD ---- */
static enum { LCD_OFF, LCD_INIT, LCD_RUN, LCD_DEAD } lcd;
static bsp_disp_t disp;
static bool disp_want, digits_ok;
static uint32_t lcd_at, busy_at;
static uint8_t lcd_tries;
static scene_t shown, scene;
static uint16_t bufs[2][BAND_H * SCREEN_W];
static layout_t rows[2];
static uint32_t rows_gen, retry_at;
static uint16_t dirty;                          /* 每位一个 8 行块 */
static uint8_t back, line_no, layout_todo;
static bool band_ready, lit, sending;
static uint8_t seg_shown[8];

enum { ROW0_Y = 14, ROW1_Y = 42, BAR_Y = 73 };
static const uint8_t row_y[2] = {ROW0_Y, ROW1_Y};

static uint16_t bands_of(unsigned y, unsigned h) {
    uint16_t m = 0;
    for (unsigned b = y / BAND_H; b <= (y + h - 1) / BAND_H; b++) m |= (uint16_t)(1u << b);
    return m;
}

static void lcd_restart(uint32_t now) {
    bsp_backlight(0);
    lit = false;
    sending = band_ready = false;
    line_no = 0;
    dirty = (1u << BANDS) - 1;
    layout_todo = 3;
    if (lcd_tries++ >= LCD_RETRY) { lcd = LCD_DEAD; return; }
    bsp_lcd_init_start();
    lcd = LCD_INIT;
    lcd_at = now;
}

static void lcd_failed(uint32_t now) {
    lcd_faults++;
    lcd_restart(now);
}

static void display_power(bool on, uint32_t now) {
    if (on != disp_want) {
        disp_want = on;
        if (!on) bsp_backlight(0);
        if (!on && lcd == LCD_RUN && sending && bsp_lcd_busy()) bsp_lcd_wait(0);
        bsp_disp_power(on);
    }
    disp = bsp_disp_poll();
    if (disp != BSP_DISP_ON) { lcd = LCD_OFF; digits_ok = lit = false; return; }
    if (!digits_ok) {
        digits_ok = bsp_digits_init() && bsp_digits_intensity(APP_DIGIT_LEVEL);
        memset(seg_shown, 0, sizeof seg_shown);
    }
    if (lcd == LCD_OFF) { lcd_tries = 0; lcd_restart(now); }
    if (lcd == LCD_INIT) {
        if (bsp_lcd_init_done()) { lcd = LCD_RUN; shown = scene; }
        else if (now - lcd_at >= LCD_INIT_TTL_MS) lcd_failed(now);
    }
}

/* 一轮全部块发完后才换下一份画面，同一行字不会半新半旧。 */
static void scene_latch(uint32_t now) {
    uint32_t gen = glyph_cache_generation();
    /* 有字形到达，或该重问一次缺字时，重排含方框的行。 */
    bool retry = now - retry_at >= GLYPH_RETRY_MS && unanswered < GLYPH_GIVE_UP;
    if (retry) retry_at = now;
    for (unsigned r = 0; r < 2; r++) {
        const textline_t *a = &shown.row[r], *b = &scene.row[r];
        if (strcmp(a->s, b->s) || a->x != b->x || a->color != b->color ||
            (rows[r].missing && (rows_gen != gen || retry))) {
            dirty |= bands_of(row_y[r], GLYPH_H);
            layout_todo |= (uint8_t)(1u << r);
        }
    }
    rows_gen = gen;
    if (shown.bar != scene.bar) dirty |= bands_of(BAR_Y, SCREEN_H - BAR_Y);
    if (dirty) shown = scene;
}

static void draw_line(unsigned y, uint16_t *px) {
    for (unsigned x = 0; x < SCREEN_W; x++) px[x] = COL_BG;
    for (unsigned r = 0; r < 2; r++)
        if (y - row_y[r] < GLYPH_H) text_row(&rows[r], y - row_y[r], shown.row[r].color, px);
    if (y >= BAR_Y) for (unsigned x = 0; x < shown.bar; x++) px[x] = COL_BAR;
}

/* 每次只排一行字或画一行像素。发送走 DMA，另一块缓冲同时画下一块。 */
static void render(uint32_t now) {
    if (lcd != LCD_RUN) return;
    if (sending) {
        if (!bsp_lcd_busy()) {
            sending = false;
            lcd_tries = 0;
            if (!dirty && !band_ready && !lit) { bsp_backlight(APP_BACKLIGHT); lit = true; }
        } else if (now - busy_at >= LCD_STUCK_MS) {
            bsp_lcd_wait(0);
            lcd_failed(now);
            return;
        }
    }
    if (!dirty && !band_ready) {
        if (!sending) scene_latch(now);
        return;
    }
    if (layout_todo) {
        unsigned r = layout_todo & 1 ? 0 : 1;
        text_layout(&rows[r], shown.row[r].s, shown.row[r].x);
        layout_todo &= (uint8_t)~(1u << r);
        return;
    }
    static unsigned band;
    if (!band_ready) {
        if (!line_no) for (band = 0; !(dirty >> band & 1); band++) {}
        unsigned y = band * BAND_H + line_no;
        draw_line(y, bufs[back] + line_no * SCREEN_W);
        if (++line_no == BAND_H || y + 1 == SCREEN_H) {
            dirty &= (uint16_t)~(1u << band);
            band_ready = true;
        }
    } else if (!sending) {
        if (!bsp_lcd_window(0, (uint16_t)(band * BAND_H), SCREEN_W, line_no) ||
            !bsp_lcd_pixels(bufs[back], (size_t)line_no * SCREEN_W)) {
            lcd_failed(now);
            return;
        }
        sending = true;
        busy_at = now;
        band_ready = false;
        line_no = 0;
        back ^= 1;
    }
}

/* ---- 主流程 ---- */
void app_init(void) {
    panel_init(&panel);
    input_init(&input);
    view_init(&view);
    glyph_cache_reset();
    last_ms = fed_at = bsp_millis();
    last_enc = bsp_encoder();
    link_ = LINK_USB_OFF;
    input_mute_held(&input, bsp_keys_raw());
    bsp_usb_start();
    bsp_wdg_start(WDG_TIMEOUT_MS);
}

void app_step(void) {
    uint32_t now = bsp_millis();
    link_update();
    receive(now);
    if (now != last_ms) {
        panel_tick(&panel, now);
        inputs(now);
        display_power(link_ == LINK_OPEN || link_ == LINK_CLOSED, now);
        view_scene(&view, &panel, link_, disp == BSP_DISP_LOCKED, now, &scene);
        bsp_lamp(BSP_LAMP_CUE, scene.cue);
        bsp_lamp(BSP_LAMP_PLAY, scene.play);
        bsp_lamp(BSP_LAMP_A, scene.a);
        bsp_lamp(BSP_LAMP_B, scene.b);
        if (digits_ok && memcmp(seg_shown, scene.seg, 8) && bsp_digits_write(scene.seg))
            memcpy(seg_shown, scene.seg, 8);
        request_glyph(now);
        /* 走到这里说明整轮跑完且毫秒节拍在走。屏或显示供电故障不影响喂狗，
         * 否则一块坏屏会让按键和 USB 也反复复位。 */
        if (now - fed_at >= WDG_FEED_MS) { bsp_wdg_feed(); fed_at = now; }
    }
    render(now);
}
