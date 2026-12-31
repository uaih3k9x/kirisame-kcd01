#include "auth.h"
#include "check.h"
#include "console.h"
#include "pattern.h"
#include "runner.h"
#include <string.h>

static step_status_t result[4];
static uint16_t why[4];
static unsigned entered, changes;
static void enter(uint32_t now) { (void)now; entered++; }
static void changed(unsigned id) { (void)id; changes++; }
#define POLL(n) static step_status_t poll##n(uint32_t e, uint16_t *d) { (void)e; *d = why[n]; return result[n]; }
POLL(0) POLL(1) POLL(2) POLL(3)
static const step_t steps[4] = {
    { "a", 100, ST_FAIL, WHY_TIMEOUT, false, enter, poll0 },
    { "b", 100, ST_SKIP, WHY_NOT_AUTHORIZED, false, enter, poll1 },
    { "c", 100, ST_FAIL, WHY_TIMEOUT, true, enter, poll2 },
    { "d", 100, ST_FAIL, WHY_TIMEOUT, false, NULL, poll3 },
};
static report_t rep;
static runner_t run = { .steps = steps, .report = &rep, .changed = changed };

static void nothing_blocks_the_sequence(void) {
    uint32_t t = 0xffffff00u, t0 = t;
    for (int i = 0; i < 4; i++) result[i] = ST_RUNNING;   /* 所有外设都没反应 */
    why[3] = 0x123;
    runner_start(&run, 0, 3);
    while (runner_busy(&run)) {
        runner_tick(&run, t++, false);
        CHECK(t - t0 < 400);
    }
    CHECK(rep.finished && entered == 2 && changes == 7);
    CHECK(rep.status[0] == ST_FAIL && rep.detail[0] == WHY_TIMEOUT);
    CHECK(rep.status[1] == ST_SKIP && rep.detail[1] == WHY_NOT_AUTHORIZED);
    CHECK(rep.status[2] == ST_SKIP && rep.detail[2] == WHY_DISPLAY_OFF);
    CHECK(rep.status[3] == ST_FAIL && rep.detail[3] == 0x123);   /* 步骤自己的原因优先 */
}

static void results_and_rerun(void) {
    memset(why, 0, sizeof why);
    result[2] = ST_RUNNING;
    runner_start(&run, 2, 2);
    CHECK(!rep.finished && rep.status[1] == ST_SKIP);   /* 只重跑指定步骤 */
    runner_tick(&run, 0, true);
    runner_tick(&run, 1, true);
    CHECK(rep.status[2] == ST_RUNNING);
    runner_tick(&run, 2, false);                         /* 中途断电 */
    CHECK(rep.status[2] == ST_FAIL && rep.detail[2] == WHY_DISPLAY_OFF && rep.finished);

    result[0] = ST_CONFIRM;
    runner_start(&run, 0, 0);
    runner_tick(&run, 0, false);
    runner_tick(&run, 1, false);
    CHECK(rep.status[0] == ST_CONFIRM);
    CHECK(!runner_confirm(&run, 1, true) && !runner_confirm(&run, 99, true));
    CHECK(runner_confirm(&run, 0, false) && rep.detail[0] == WHY_REJECTED);
    CHECK(!runner_confirm(&run, 0, true));               /* 已有结论，不能再改 */

    rep.crashed_steps = 1;
    entered = 0;
    runner_start(&run, 0, 0);
    runner_tick(&run, 0, false);
    CHECK(rep.status[0] == ST_FAIL && rep.detail[0] == WHY_CRASHED && entered == 0);
}

static cmd_t feed(const char *s, uint32_t *arg) {
    static console_t c;
    cmd_t last = CMD_NONE;
    for (; *s; s++) {
        cmd_t got = console_feed(&c, (uint8_t)*s, arg);
        if (got) last = got;
    }
    return last;
}

static void commands(void) {
    uint32_t a = 0;
    CHECK(feed("GO\r\n", &a) == CMD_GO);
    CHECK(feed("OK 5\n", &a) == CMD_OK && a == 5);
    CHECK(feed("BL 255\n", &a) == CMD_BL && a == 255);
    CHECK(feed("BL 256\n", &a) == CMD_BAD);
    CHECK(feed("BL\n", &a) == CMD_BAD);
    CHECK(feed("GO 1\n", &a) == CMD_BAD);
    CHECK(feed("OK 4294967301\n", &a) == CMD_BAD);
    CHECK(feed("OK -1\n", &a) == CMD_BAD);
    CHECK(feed("OK \n", &a) == CMD_BAD);
    CHECK(feed("GOOOOOOOOOOOOOOOOOOOOOOOOOOOOOOOOO\n", &a) == CMD_BAD);
    CHECK(feed("\n\n", &a) == CMD_NONE);
    CHECK(feed("STATUS\n", &a) == CMD_STATUS);
    CHECK(feed("SKIP 8\n", &a) == CMD_SKIP && a == 8);
}

static void hold_to_authorize(void) {
    enum { MODE = 8 };
    auth_hold_t h = { 0 };
    uint32_t t = 0xfffffc00u;
    for (int i = 0; i < 5000; i++) CHECK(!auth_hold(&h, MODE, MODE, t++));   /* 脚一直为低 */
    CHECK(!auth_hold(&h, 0, MODE, t));
    for (int i = 0; i < 2000; i++) CHECK(!auth_hold(&h, MODE, MODE, t++));
    CHECK(auth_hold(&h, MODE, MODE, t));
    for (int i = 0; i < 5000; i++) CHECK(!auth_hold(&h, MODE, MODE, t++));   /* 不松手不重复 */
    for (int i = 0; i < 20000; i++) CHECK(!auth_hold(&h, i % 1000 ? MODE : 0, MODE, t++));   /* 跳动 */
    CHECK(!auth_hold(&h, 0, MODE, t));
    for (int i = 0; i < 5000; i++) CHECK(!auth_hold(&h, 0x3f, MODE, t++));   /* 所有脚同时为低 */
}

static void answer_from_debugger(void) {
    uint32_t ch = 77, an = 0, old;
    CHECK(!auth_boot(&ch, &an, true) && ch != 77);      /* 没有应答：每次启动换口令 */
    old = ch;
    an = auth_answer(old);
    CHECK(auth_boot(&ch, &an, true) && auth_boot(&ch, &an, true));  /* 用掉之前再复位也有效 */
    auth_void(&ch, &an);                                /* check 步骤用掉 */
    CHECK(an == 0 && ch != old && !auth_boot(&ch, &an, true));
    an = auth_answer(old);                              /* 旧应答字不能再用 */
    CHECK(!auth_boot(&ch, &an, true) && an == 0);
    an = auth_answer(ch);                               /* 断电后的残留一律不认 */
    CHECK(!auth_boot(&ch, &an, false) && an == 0);
    an = 123;
    old = ch;
    CHECK(!auth_boot(&ch, &an, true) && an == 0 && ch != old);
}

static void parts_not_fitted(void) {
    static const step_t real[STEP_COUNT] = { [STEP_KEYS] = { "k", 100, ST_FAIL, 0, false, NULL, poll0 } };
    report_t r2 = { 0 };
    runner_t r = { .steps = real, .report = &r2 };
    result[0] = ST_RUNNING;
    runner_start(&r, STEP_KEYS, STEP_KEYS);
    CHECK(!runner_skip(&r, STEP_KEYS));          /* 还没轮到 */
    runner_tick(&r, 0, false);
    CHECK(!runner_skip(&r, STEP_VDD) && !runner_skip(&r, STEP_CHECK) && !runner_skip(&r, 99));
    CHECK(runner_skip(&r, STEP_KEYS) && r2.finished && !runner_busy(&r));
    CHECK(r2.status[STEP_KEYS] == ST_SKIP && r2.detail[STEP_KEYS] == WHY_NOT_FITTED);
}

static void formatting(void) {
    char b[16], *p = put_str(b, b + sizeof b, "x=");
    p = put_dec(p, b + sizeof b, INT32_MIN);
    CHECK(!strcmp(b, "x=-2147483648"));
    put_hex(p, b + sizeof b, 0xabcdef01u);
    CHECK(!strcmp(b, "x=-2147483648ab"));   /* 截断且有结尾 */
}

static void patterns(void) {
    uint16_t top[PAT_W], mid[PAT_W], row[PAT_W];
    pattern_row(PAT_BLUE, 40, row);
    CHECK(row[0] == 0x001f && row[283] == 0x001f);
    pattern_row(PAT_FRAME, 0, row);
    for (int x = 0; x < PAT_W; x++) CHECK(row[x] == 0xffff);
    pattern_row(PAT_FRAME, 8, top);
    CHECK(top[0] == 0xffff && top[1] == 0 && top[8] == 0xf800 && top[275] == 0x07e0 && top[283] == 0xffff);
    pattern_row(PAT_FRAME, 67, row);
    CHECK(row[8] == 0x001f && row[275] == 0xffff);
    pattern_row(PAT_FRAME, 20, mid);   /* F 最上一横，占满 30 像素 */
    CHECK(mid[127] == 0xffe0 && mid[156] == 0xffe0 && mid[126] == 0 && mid[157] == 0);
    pattern_row(PAT_FRAME, 55, mid);   /* 最下一格只剩左边一竖 */
    CHECK(mid[127] == 0xffe0 && mid[133] == 0);
}

/* 供 Python 测试解码，保证两端布局一致。 */
static void write_sample(const char *path) {
    static uint8_t ram[512];
    report_t r = { .magic = REPORT_MAGIC, .version = REPORT_VERSION, .size = sizeof r,
        .uptime_ms = 12345, .boots = 3, .reset_flags = 0x0c000000, .hclk_hz = 48000000,
        .vdd_mv = 3301, .encoder = -8, .crashed_steps = 2, .clock = 1, .current = 9,
        .finished = 1, .display = 2, .lock = 0, .challenge = 0x12345678, .keys_seen = 0x3e, .usb = 3, .ram_mode = 4 };
    r.status[STEP_KEYS] = ST_FAIL;
    r.detail[STEP_KEYS] = WHY_KEYS_MISSING | 1;
    const uint32_t core[10] = { 0x4b434442, 3, 0, 0, 0, 1, 7, 0x1234, 0, 0 };
    memcpy(ram, core, sizeof core);
    memcpy(ram + 64, &r, sizeof r);
    FILE *f = fopen(path, "wb");
    CHECK(f && fwrite(ram, 1, sizeof ram, f) == sizeof ram);
    fclose(f);
}

int main(int argc, char **argv) {
    nothing_blocks_the_sequence();
    results_and_rerun();
    commands();
    hold_to_authorize();
    answer_from_debugger();
    parts_not_fitted();
    formatting();
    patterns();
    if (argc > 1) write_sample(argv[1]);
    puts("bringup 逻辑测试通过");
    return 0;
}
