#include "view.h"
#include "text.h"
#include <string.h>

void view_init(view_t *v) {
    memset(v, 0, sizeof *v);
}

void view_note(view_t *v, const char *text, uint32_t now) {
    v->note = text;
    v->note_at = now;
}

ui_t view_state(const panel_t *p, usb_link_t link, uint32_t now) {
    if (link == LINK_USB_OFF || link == LINK_SUSPENDED) return UI_DARK;
    if (link == LINK_CLOSED) return UI_NO_HOST;
    if (panel_online(p, now)) return p->player.state == ST_EMPTY ? UI_EMPTY : UI_LIVE;
    if (p->seen_bad) return UI_BAD_DATA;
    if (p->seen_stale) return UI_STALE;
    return p->seen_state ? UI_LOST : UI_NO_DATA;
}

/* 提示只反映主机已确认的结果，按下按键本身不算成功。 */
static void notes(view_t *v, const panel_t *p, ui_t ui, uint32_t now) {
    static const char *const modes[] = {"PLAY ALL", "REPEAT ONE", "RANDOM"};
    static const char *const drives[] = {NULL, "DRIVE A", "DRIVE B"};
    bool live = ui == UI_LIVE || ui == UI_EMPTY;
    if (p->ack != v->ack_seen) {
        if (p->ack == ACCEPTED && p->last_action == SET_CUE) view_note(v, "CUE SET", now);
        if (p->ack == ACCEPTED && p->last_action == STOP) view_note(v, "STOP", now);
        if (p->ack == REJECTED) view_note(v, "NOT AVAILABLE", now);
        if (p->ack == TIMED_OUT) view_note(v, "NO REPLY", now);
        v->ack_seen = p->ack;
    }
    if (live && v->live_seen && p->player.mode != v->mode_seen)
        view_note(v, modes[p->player.mode], now);
    if (live && v->live_seen && p->drive != v->drive_seen && v->drive_seen && p->drive)
        view_note(v, drives[p->drive], now);
    if (live) { v->mode_seen = p->player.mode; v->drive_seen = p->drive; }
    v->live_seen = live;
    if (v->note && now - v->note_at >= NOTE_MS) v->note = NULL;
}

/* 放得下就居中。放不下时开头停一下，滚到末尾再停，然后回到开头。 */
static void put(textline_t *t, const char *s, uint16_t color, scroll_t *r, uint32_t dt) {
    int w = (int)text_width(s), over = w - (SCREEN_W - 8);
    strcpy(t->s, s);
    t->color = color;
    if (over <= 0) {
        if (r) r->key[0] = 0;
        t->x = (int16_t)((SCREEN_W - w) / 2);
        return;
    }
    t->x = 4;
    if (!r) return;
    if (strcmp(r->key, s)) {
        strcpy(r->key, s);
        r->ms = 0;
    } else r->ms += dt;
    if (r->ms < SCROLL_HEAD_MS) return;
    uint32_t px = (r->ms - SCROLL_HEAD_MS) * SCROLL_PX_S / 1000;
    uint32_t end = (uint32_t)over * 1000 / SCROLL_PX_S + 1 + SCROLL_HEAD_MS + SCROLL_TAIL_MS;
    if (r->ms >= end) { r->ms = 0; return; }
    t->x = (int16_t)(4 - (px < (uint32_t)over ? (int)px : over));
}

void view_scene(view_t *v, const panel_t *p, usb_link_t link, bool disp_locked, uint32_t now, scene_t *out) {
    static const char *const text[][2] = {
        [UI_NO_HOST]  = {"KCD-01", "WAITING FOR HOST"},
        [UI_NO_DATA]  = {"KCD-01", "HOST OPEN, NO STATUS"},
        [UI_BAD_DATA] = {"KCD-01", "BAD DATA FROM HOST"},
        [UI_STALE]    = {"KCD-01", "OLD DATA FROM HOST"},
        [UI_LOST]     = {"KCD-01", "HOST NOT RESPONDING"},
        [UI_EMPTY]    = {"NO DISC", ""},
    };
    ui_t ui = view_state(p, link, now);
    notes(v, p, ui, now);
    memset(out, 0, sizeof *out);
    out->ui = ui;
    digits_blank(out->seg);
    if (ui == UI_DARK) return;

    const player_t *q = &p->player;
    if (ui == UI_LIVE) {
        out->cue = q->state == ST_CUE;
        out->play = q->state == ST_PLAY || (q->state == ST_PAUSE && now % BLINK_MS < BLINK_MS / 2);
        digits_time(q, v->remain, out->seg);
        uint32_t pos = q->pos < q->total ? q->pos : q->total;
        out->bar = q->total ? (uint16_t)(pos * (uint32_t)SCREEN_W / q->total) : 0;
    }
    if (ui == UI_LIVE || ui == UI_EMPTY) {
        out->a = p->drive == DRV_A;
        out->b = p->drive == DRV_B;
    }
    if (disp_locked) {             /* 屏和数码管已断电，只剩灯能说话 */
        out->a = now % 500 < 250;
        out->b = !out->a;
    }

    uint32_t dt = ui == UI_LIVE && q->state == ST_PLAY ? now - v->scroll_at : 0;
    v->scroll_at = now;
    scroll_t *r = v->scroll;

    if (ui != UI_LIVE) {
        bool warn = ui == UI_BAD_DATA || ui == UI_STALE || ui == UI_LOST;
        /* 无盘时主机可能在标题行写了原因，例如 READ ERROR。 */
        const char *top = ui == UI_EMPTY && p->line[0][0] ? p->line[0] : text[ui][0];
        put(&out->row[0], top, COL_TITLE, NULL, 0);
        put(&out->row[1], ui == UI_EMPTY && top != text[ui][0] ? "NO DISC" : text[ui][1],
            warn ? COL_WARN : COL_STATUS, NULL, 0);
    } else if (v->two_lines && (p->line[1][0] || p->line[2][0])) {
        put(&out->row[0], p->line[1], COL_MAIN, &r[0], dt);
        put(&out->row[1], p->line[2], COL_SUB, &r[1], dt);
    } else {
        char track[] = "TRACK 00";
        track[6] = (char)('0' + q->track / 10);
        track[7] = (char)('0' + q->track % 10);
        put(&out->row[0], p->line[0][0] ? p->line[0] : track, COL_SUB, &r[0], dt);
        put(&out->row[1], p->line[1], COL_MAIN, &r[1], dt);
    }
    if (v->note) {
        put(&out->row[0], v->note, COL_NOTE, NULL, 0);
        put(&out->row[1], "", COL_STATUS, NULL, 0);
    }
}
