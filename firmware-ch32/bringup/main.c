/* KCD-01 W1 首板体检。
 * 主循环从不阻塞；每一步限时，失败就记录并继续（见 runner.c）。
 * 结果有三个出口：USB 串口、SDI 打印、固定 RAM 地址 0x20000040 的结果块。
 * 显示供电必须由人授权，且每次授权只用一次：
 *   电脑发 GO；或由 LinkE 往结果块写应答字再复位；或在 check 步骤长按 MODE 键 2 秒。 */
#include "auth.h"
#include "bsp.h"
#include "console.h"
#include "pattern.h"
#include "runner.h"

enum {
    KEY_COUNT = 6, DEBOUNCE_MS = 15, KEYS_WAIT_MS = 60000,
    BL_DEFAULT = 64, PATTERN_MS = 2500, DIGIT_MS = 400,
    LAMP_MS = 600
};

/* 只写字段也必须真的落到 RAM：主循环末尾有编译屏障。 */
__attribute__((section(".noinit.app"), used)) static report_t result;

static runner_t runner;
static console_t console;
static bool authorized;          /* 人已授权，等 check 步骤取走 */
static bool granted;             /* check 已通过，等 power 步骤用掉 */
static bool lamps_owned;
static auth_hold_t hold;
static uint8_t keys, keys_pressed, keys_done;
static uint16_t enc_last;
static int32_t enc_min, enc_max, enc_start;

/* ---- 输出 ---- */
typedef struct { char b[96]; char *p; } line_t;
static void begin(line_t *l, const char *kind) {
    l->p = put_str(l->b, l->b + sizeof l->b - 1, kind);
}
static void num(line_t *l, int32_t v) {
    const char *end = l->b + sizeof l->b - 1;
    l->p = put_dec(put_str(l->p, end, ","), end, v);
}
static void hex(line_t *l, uint32_t v) {
    const char *end = l->b + sizeof l->b - 1;
    l->p = put_hex(put_str(l->p, end, ","), end, v);
}
static void text(line_t *l, const char *s) {
    const char *end = l->b + sizeof l->b - 1;
    l->p = put_str(put_str(l->p, end, ","), end, s);
}
static void finish(line_t *l, bool sdi) {
    *l->p++ = '\n';     /* 前面都留了一个字节给它 */
    size_t n = (size_t)(l->p - l->b);
    (void)bsp_usb_write(l->b, n);
    if (sdi) bsp_sdi_write(l->b, n);
}
static void note(const char *s) {
    line_t l;
    begin(&l, "N");
    text(&l, s);
    finish(&l, true);
}

static const step_t steps[STEP_COUNT];

static void say_boot(void) {
    bsp_info_t i = bsp_info();
    line_t l;
    begin(&l, "B");
    num(&l, REPORT_VERSION);
    num(&l, (int32_t)i.boots);
    num(&l, result.clock);
    num(&l, (int32_t)result.hclk_hz);
    hex(&l, i.reset_flags);
    num(&l, i.ram_mode);
    num(&l, (int32_t)i.traps);
    finish(&l, true);
}

static void say_step(unsigned id) {
    line_t l;
    begin(&l, "S");
    num(&l, (int32_t)id);
    text(&l, steps[id].name);
    num(&l, result.status[id]);
    num(&l, result.detail[id]);
    finish(&l, true);
}

static void say_all(void) {
    say_boot();
    for (unsigned i = 0; i < STEP_COUNT; i++) say_step(i);
}

/* ---- 灯 ---- */
static void lamps(unsigned mask) {
    for (unsigned i = 0; i < BSP_LAMP_COUNT; i++) bsp_lamp((bsp_lamp_t)i, mask >> i & 1);
}
static void lamp_enter(uint32_t now) {
    (void)now;
    lamps_owned = true;
}
static step_status_t lamp_sequence(uint32_t elapsed, unsigned rounds) {
    unsigned i = elapsed / LAMP_MS;
    if (i >= rounds * BSP_LAMP_COUNT) {
        lamps_owned = false;
        lamps(0);
        return ST_CONFIRM;
    }
    lamps(1u << (i % BSP_LAMP_COUNT));
    return ST_RUNNING;
}
static step_status_t lamp_poll(uint32_t elapsed, uint16_t *detail) {
    (void)detail;
    return lamp_sequence(elapsed, 1);
}
static step_status_t lamps_poll(uint32_t elapsed, uint16_t *detail) {
    (void)detail;
    return lamp_sequence(elapsed, 2);
}

/* ---- 时钟、V33、USB ---- */
static step_status_t clock_poll(uint32_t elapsed, uint16_t *detail) {
    (void)elapsed;
    if (bsp_clock() == BSP_CLK_HSE) return ST_PASS;
    *detail = bsp_clock() == BSP_CLK_HSI ? WHY_HSI : WHY_NO_PLL;
    return ST_FAIL;
}

static step_status_t vdd_poll(uint32_t elapsed, uint16_t *detail) {
    (void)elapsed;
    /* LDO 约 +-1.5%，内部基准 +-2.5%，合并后放宽到 3.15..3.45 V。 */
    if (result.vdd_mv >= 3150 && result.vdd_mv <= 3450) return ST_PASS;
    *detail = WHY_VDD_RANGE;
    return ST_FAIL;
}

static bool usb_started;
static void usb_enter(uint32_t now) {
    (void)now;
    usb_started = bsp_usb_start();
}
static step_status_t usb_poll(uint32_t elapsed, uint16_t *detail) {
    (void)elapsed;
    if (!usb_started) {
        *detail = WHY_USB_CLOCK;
        return ST_FAIL;
    }
    return bsp_usb_configured() ? ST_PASS : ST_RUNNING;
}

/* ---- 显示供电 ---- */
static void revoke(void) {
    authorized = granted = false;
    auth_void(&result.challenge, &result.answer);
    __asm__ volatile("" ::: "memory");
}
static void check_enter(uint32_t now) {
    (void)now;
    granted = false;
    hold = (auth_hold_t){ 0 };
    if (!authorized) note("check V5 and LCD_3V3 to GND with power off, then authorize");
}
static step_status_t check_poll(uint32_t elapsed, uint16_t *detail) {
    (void)elapsed;
    (void)detail;
    if (!authorized && !auth_hold(&hold, keys, BSP_KEY_MODE, bsp_millis())) return ST_RUNNING;
    revoke();                           /* 先作废，再放行 */
    granted = true;
    return ST_PASS;
}

static uint32_t power_on_at;
static bool powered;
static void power_enter(uint32_t now) {
    (void)now;
    powered = bsp_disp_poll() == BSP_DISP_ON;
    power_on_at = 0;
}
static step_status_t power_poll(uint32_t elapsed, uint16_t *detail) {
    bsp_disp_t st = bsp_disp_poll();
    if (st == BSP_DISP_LOCKED) {
        granted = false;
        *detail = bsp_disp_lock() == BSP_LOCK_RESET_IN_RAMP ? WHY_RESET_IN_RAMP : WHY_V33_LOW;
        return ST_FAIL;
    }
    if (st == BSP_DISP_OFF) {
        if (powered || !granted) {      /* 刚打开又被 OFF 命令关掉，或没有授权 */
            *detail = powered ? WHY_DISPLAY_OFF : WHY_NOT_AUTHORIZED;
            return powered ? ST_FAIL : ST_SKIP;
        }
        granted = false;                /* 先用掉授权再上电 */
        powered = true;
        power_on_at = elapsed;
        (void)bsp_disp_power(true);
        return ST_RUNNING;
    }
    /* 稳定半秒也只说明 V33 没被拖低。V5、LCD_3V3 必须用万用表确认。 */
    return st == BSP_DISP_ON && elapsed - power_on_at >= 600 ? ST_CONFIRM : ST_RUNNING;
}

/* ---- 屏 ---- */
static uint16_t rows[2][PAT_W];
static unsigned pat, pat_y;
static uint32_t pat_since;
static uint8_t backlight = BL_DEFAULT;
static void lcd_enter(uint32_t now) {
    pat = 0;
    pat_y = 0;
    pat_since = now;
    bsp_backlight(0);
    bsp_lcd_init_start();
}
static step_status_t lcd_poll(uint32_t elapsed, uint16_t *detail) {
    (void)elapsed;
    if (!bsp_lcd_init_done()) return ST_RUNNING;
    if (pat_y < PAT_H) {
        if (bsp_lcd_busy()) return ST_RUNNING;
        if (pat_y == 0 && !bsp_lcd_window(0, 0, PAT_W, PAT_H)) {
            *detail = WHY_BUS;
            return ST_FAIL;
        }
        uint16_t *row = rows[pat_y & 1];
        pattern_row((pattern_t)pat, pat_y, row);
        if (!bsp_lcd_pixels(row, PAT_W)) {
            *detail = WHY_BUS;
            return ST_FAIL;
        }
        if (++pat_y == PAT_H) pat_since = bsp_millis();
        return ST_RUNNING;
    }
    if (bsp_lcd_busy()) return ST_RUNNING;
    if (pat == 0) bsp_backlight(backlight);     /* 首帧画完才亮 */
    if (pat == PAT_COUNT - 1) return ST_CONFIRM;    /* 边框和 F 留在屏上 */
    if (bsp_millis() - pat_since >= PATTERN_MS) {
        pat++;
        pat_y = 0;
    }
    return ST_RUNNING;
}

/* ---- 数码管：先逐段（八位同显），再逐位，最后停在 01234567 ---- */
static unsigned dig_phase;
static void digits_enter(uint32_t now) {
    (void)now;
    dig_phase = ~0u;
}
static step_status_t digits_poll(uint32_t elapsed, uint16_t *detail) {
    static const uint8_t font[8] = { 0x7e, 0x30, 0x6d, 0x79, 0x33, 0x5b, 0x5f, 0x70 };
    static const uint8_t order[8] = { 0x40, 0x20, 0x10, 0x08, 0x04, 0x02, 0x01, 0x80 };  /* A..G, DP */
    unsigned phase = elapsed / DIGIT_MS;
    uint8_t seg[8];
    bool ok = true;
    if (phase == dig_phase) return ST_RUNNING;
    if (dig_phase == ~0u) ok = bsp_digits_init();
    dig_phase = phase;
    for (unsigned i = 0; i < 8; i++) {
        if (phase < 8) seg[i] = order[phase];
        else if (phase < 16) seg[i] = i == phase - 8 ? 0xff : 0;
        else seg[i] = font[i];
    }
    if (!ok || !bsp_digits_write(seg)) {
        *detail = WHY_BUS;
        return ST_FAIL;
    }
    return phase < 16 ? ST_RUNNING : ST_CONFIRM;
}

/* ---- 按键与编码器：全程实时回报，步骤只负责判定 ---- */
static void inputs(uint32_t now) {
    static uint32_t changed_at[KEY_COUNT];
    static uint32_t enc_said;
    static int32_t enc_told;
    uint8_t raw = bsp_keys_raw();
    for (unsigned i = 0; i < KEY_COUNT; i++) {
        uint8_t bit = (uint8_t)(1u << i);
        if (!((raw ^ keys) & bit)) {
            changed_at[i] = now;
        } else if (now - changed_at[i] >= DEBOUNCE_MS) {
            keys ^= bit;
            changed_at[i] = now;
            if (keys & bit) keys_pressed |= bit;
            else if (keys_pressed & bit) keys_done |= bit;
            line_t l;
            begin(&l, "K");
            num(&l, (int32_t)i);
            num(&l, (keys & bit) != 0);
            finish(&l, true);
        }
    }
    uint16_t e = bsp_encoder();
    result.encoder += (int16_t)(e - enc_last);
    enc_last = e;
    if (result.encoder < enc_min) enc_min = result.encoder;
    if (result.encoder > enc_max) enc_max = result.encoder;
    if (result.encoder != enc_told && now - enc_said >= 50) {
        enc_told = result.encoder;
        enc_said = now;
        line_t l;
        begin(&l, "E");
        num(&l, enc_told);
        finish(&l, true);
    }
}

static void keys_enter(uint32_t now) {
    (void)now;
    keys_pressed = keys;                /* 一开始就为低的脚算按下，不会被当成未安装 */
    keys_done = 0;
}
static step_status_t keys_poll(uint32_t elapsed, uint16_t *detail) {
    if (keys_done == BSP_KEY_ALL) return ST_PASS;
    if (elapsed < KEYS_WAIT_MS) return ST_RUNNING;
    if (!keys_pressed) {                /* 一个键都没动过：按未安装处理 */
        *detail = WHY_NOT_FITTED;
        return ST_SKIP;
    }
    *detail = (uint16_t)(WHY_KEYS_MISSING | (BSP_KEY_ALL & ~keys_done));
    return ST_FAIL;
}

static void encoder_enter(uint32_t now) {
    (void)now;
    enc_start = enc_min = enc_max = result.encoder;
}
static step_status_t encoder_poll(uint32_t elapsed, uint16_t *detail) {
    bool cw = enc_max - enc_start >= 4, ccw = enc_start - enc_min >= 4;
    (void)elapsed;
    if (cw && ccw) return ST_PASS;
    *detail = cw || ccw ? WHY_ONE_DIRECTION : WHY_NO_MOTION;
    return ST_RUNNING;
}

/* 顺序即 step_id_t。名称同时出现在串口协议里。 */
static const step_t steps[STEP_COUNT] = {
    [STEP_LAMP]    = { "lamp",    10000, ST_FAIL, WHY_TIMEOUT, false, lamp_enter, lamp_poll },
    [STEP_CLOCK]   = { "clock",    1000, ST_FAIL, WHY_TIMEOUT, false, NULL, clock_poll },
    [STEP_VDD]     = { "vdd",      1000, ST_FAIL, WHY_TIMEOUT, false, NULL, vdd_poll },
    [STEP_USB]     = { "usb",     10000, ST_FAIL, WHY_NO_ENUM, false, usb_enter, usb_poll },
    [STEP_CHECK]   = { "check",   60000, ST_SKIP, WHY_NOT_AUTHORIZED, false, check_enter, check_poll },
    [STEP_POWER]   = { "power",    5000, ST_FAIL, WHY_TIMEOUT, false, power_enter, power_poll },
    [STEP_LCD]     = { "lcd",     30000, ST_FAIL, WHY_TIMEOUT, true, lcd_enter, lcd_poll },
    [STEP_DIGITS]  = { "digits",  15000, ST_FAIL, WHY_TIMEOUT, true, digits_enter, digits_poll },
    [STEP_KEYS]    = { "keys",    62000, ST_FAIL, WHY_TIMEOUT, false, keys_enter, keys_poll },
    [STEP_ENCODER] = { "encoder", 30000, ST_FAIL, WHY_TIMEOUT, false, encoder_enter, encoder_poll },
    [STEP_LAMPS]   = { "lamps",   10000, ST_FAIL, WHY_TIMEOUT, false, lamp_enter, lamps_poll },
};

/* ---- 命令 ---- */
static void authorize(void) {
    if (runner_busy(&runner) && runner.cur > STEP_CHECK) {
        note("busy, authorize again when finished");
        return;
    }
    authorized = true;
    if (!runner_busy(&runner)) runner_start(&runner, STEP_CHECK, STEP_DIGITS);
}

static void command(cmd_t cmd, uint32_t arg) {
    switch (cmd) {
    case CMD_STATUS:
        say_all();
        break;
    case CMD_GO:
        authorize();
        break;
    case CMD_OFF:
        revoke();
        (void)bsp_disp_power(false);
        note("display off");
        break;
    case CMD_OK:
    case CMD_NG:
        if (!runner_confirm(&runner, arg, cmd == CMD_OK)) note("step is not waiting for confirmation");
        break;
    case CMD_SKIP:
        if (!runner_skip(&runner, arg)) note("this step cannot be skipped now");
        else if (arg == STEP_LAMP || arg == STEP_LAMPS) lamps_owned = false;
        break;
    case CMD_RUN:
        if (arg >= STEP_COUNT) note("no such step");
        else if (runner_busy(&runner)) note("busy");
        else runner_start(&runner, arg, arg);
        break;
    case CMD_BL:
        backlight = (uint8_t)arg;
        bsp_backlight(backlight);
        break;
    case CMD_DIM:
        if (!bsp_digits_intensity((uint8_t)arg)) note("display is off");
        break;
    case CMD_RESTART:
        revoke();
        result.crashed_steps = 0;
        (void)bsp_disp_power(false);
        lamps_owned = false;
        runner_start(&runner, 0, STEP_COUNT - 1);
        break;
    default:
        note("bad command");
        break;
    }
}

static void report_init(void) {
    enum { POWER_ON = 0x08000000 };
    bsp_info_t info = bsp_info();
    bool valid = result.magic == REPORT_MAGIC && result.version == REPORT_VERSION &&
                 result.current < STEP_COUNT && !(info.reset_flags & POWER_ON);
    uint32_t crashed = valid && info.after_trap ? result.crashed_steps : 0;
    uint8_t died_in = valid ? result.status[result.current] : ST_PENDING;
    authorized = auth_boot(&result.challenge, &result.answer, valid);
    /* 上次在某一步进了异常并自动复位：记下该步，本次跳过它。 */
    if (valid && info.after_trap && died_in == ST_RUNNING && !authorized)
        crashed |= 1u << result.current;
    result = (report_t){
        .magic = REPORT_MAGIC, .version = REPORT_VERSION, .size = sizeof(report_t),
        .boots = info.boots, .reset_flags = info.reset_flags, .crashed_steps = crashed,
        .challenge = result.challenge, .answer = result.answer,
        .hclk_hz = bsp_hclk_hz(), .clock = (uint8_t)bsp_clock(), .ram_mode = info.ram_mode,
    };
}

int main(void) {
    uint32_t beat = 0;
    bool was_open = false;

    bsp_init();
    report_init();
    result.vdd_mv = bsp_vdd_mv();
    enc_last = bsp_encoder();
    runner = (runner_t){ .steps = steps, .report = &result, .changed = say_step };
    runner_start(&runner, 0, STEP_COUNT - 1);
    say_boot();

    for (;;) {
        uint32_t now = bsp_millis(), arg = 0;
        uint8_t byte;
        bsp_disp_t display = bsp_disp_poll();
        bsp_sdi_poll();
        inputs(now);

        bool open = bsp_usb_open();
        if (open && !was_open) say_all();
        was_open = open;
        while (bsp_usb_read(&byte, 1)) {
            cmd_t cmd = console_feed(&console, byte, &arg);
            if (cmd) command(cmd, arg);
        }

        runner_tick(&runner, now, display == BSP_DISP_ON);

        /* 先测完其他项再插 USB 也算数。 */
        if (!runner_busy(&runner) && result.status[STEP_USB] == ST_FAIL &&
            result.detail[STEP_USB] == WHY_NO_ENUM && bsp_usb_configured())
            runner_start(&runner, STEP_USB, STEP_USB);

        /* 平时：A 灯每秒闪一次表示活着，B 灯跟随任意按键，CUE/PLAY 跟随自己的键。 */
        if (!lamps_owned)
            lamps((keys & BSP_KEY_CUE ? 1u : 0) | (keys & BSP_KEY_PLAY ? 2u : 0) |
                  (now % 1000 < 100 ? 4u : 0) | (keys ? 8u : 0));

        result.uptime_ms = now;
        result.display = (uint8_t)display;
        result.lock = (uint8_t)bsp_disp_lock();
        result.keys_seen = keys_done;
        result.usb = (uint8_t)(usb_started | bsp_usb_configured() << 1 | open << 2);
        __asm__ volatile("" ::: "memory");
        if (now - beat >= 1000) {
            beat = now;
            result.vdd_mv = bsp_vdd_mv();
            line_t l;
            begin(&l, "T");
            num(&l, (int32_t)now);
            num(&l, (int32_t)result.vdd_mv);
            num(&l, result.display);
            num(&l, result.lock);
            finish(&l, false);
        }
    }
}
