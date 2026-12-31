#include "runner.h"

static void set(runner_t *r, unsigned id, step_status_t st, uint16_t detail) {
    r->report->status[id] = (uint8_t)st;
    r->report->detail[id] = detail;
    if (r->changed) r->changed(id);
}

bool runner_busy(const runner_t *r) { return r->cur <= r->end; }

void runner_start(runner_t *r, unsigned first, unsigned last) {
    for (unsigned i = first; i <= last; i++) {
        r->report->status[i] = ST_PENDING;
        r->report->detail[i] = WHY_NONE;
    }
    r->cur = first;
    r->end = last;
    r->report->finished = 0;
}

static void advance(runner_t *r) {
    if (++r->cur > r->end) r->report->finished = 1;
}

void runner_tick(runner_t *r, uint32_t now, bool display_ok) {
    if (!runner_busy(r)) return;
    unsigned id = r->cur;
    const step_t *s = &r->steps[id];
    r->report->current = (uint8_t)id;

    if (r->report->status[id] == ST_PENDING) {
        if (r->report->crashed_steps & (1u << id)) {
            set(r, id, ST_FAIL, WHY_CRASHED);
        } else if (s->needs_display && !display_ok) {
            set(r, id, ST_SKIP, WHY_DISPLAY_OFF);
        } else {
            r->since = now;
            set(r, id, ST_RUNNING, WHY_NONE);
            if (s->enter) s->enter(now);
            return;
        }
    } else {
        uint16_t detail = WHY_NONE;
        uint32_t elapsed = now - r->since;
        step_status_t st;
        if (s->needs_display && !display_ok) {
            st = ST_FAIL;
            detail = WHY_DISPLAY_OFF;
        } else {
            st = s->poll(elapsed, &detail);
        }
        if (st == ST_RUNNING) {
            if (elapsed < s->timeout_ms) return;
            st = s->on_timeout;
            if (!detail) detail = s->timeout_detail;
        }
        set(r, id, st, detail);
    }
    advance(r);
}

bool runner_skip(runner_t *r, unsigned id) {
    const unsigned fitted = 1u << STEP_LAMP | 1u << STEP_LCD | 1u << STEP_DIGITS |
                            1u << STEP_KEYS | 1u << STEP_ENCODER | 1u << STEP_LAMPS;
    if (id >= STEP_COUNT || !(fitted >> id & 1)) return false;
    uint8_t st = r->report->status[id];
    if (st == ST_PENDING || st == ST_PASS) return false;
    set(r, id, ST_SKIP, WHY_NOT_FITTED);
    if (st == ST_RUNNING && runner_busy(r) && r->cur == id) advance(r);
    return true;
}

bool runner_confirm(runner_t *r, unsigned id, bool ok) {
    if (id >= STEP_COUNT || r->report->status[id] != ST_CONFIRM) return false;
    set(r, id, ok ? ST_PASS : ST_FAIL, ok ? WHY_NONE : WHY_REJECTED);
    return true;
}
