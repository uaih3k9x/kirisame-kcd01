#include "input.h"
#include <string.h>

void input_init(input_t *in) { memset(in, 0, sizeof *in); }

void input_mute_held(input_t *in, uint8_t raw) {
    in->muted = raw | in->stable;
    in->delta = 0;
}

unsigned input_tick(input_t *in, uint8_t raw, int enc, uint32_t now, enum action out[INPUT_MAX]) {
    unsigned n = 0;
    for (unsigned i = 0; i < 6; i++) {
        uint8_t bit = (uint8_t)(1u << i);
        if (!((in->stable ^ raw) & bit)) {
            in->count[i] = 0;
            if (!(in->stable & bit)) in->muted &= (uint8_t)~bit;
            continue;
        }
        if (++in->count[i] < DEBOUNCE_MS) continue;
        in->count[i] = 0;
        in->stable ^= bit;
        bool down = in->stable & bit, mute = in->muted & bit;
        if (!down) in->muted &= (uint8_t)~bit;
        if (mute) continue;
        switch (bit) {
        case IN_CUE:
            if (down) { in->cue_at = now; in->cue_long = false; }
            else if (!in->cue_long) out[n++] = CUE;
            break;
        case IN_MODE:
            if (down) { in->mode_at = now; in->mode_long = false; }
            else if (!in->mode_long) out[n++] = MODE;
            break;
        case IN_PUSH:
            if (down) in->push_at = now;
            else if (!in->turned) out[n++] = SET_CUE;
            break;
        case IN_PLAY: if (down) out[n++] = PLAY_PAUSE; break;
        case IN_TIME: if (down) out[n++] = TIME; break;
        case IN_TEXT: if (down) out[n++] = TEXT; break;
        }
    }
    uint8_t live = in->stable & (uint8_t)~in->muted;
    if ((live & IN_MODE) && !in->mode_long && now - in->mode_at >= LONG_MS && n < INPUT_MAX) {
        in->mode_long = true;
        out[n++] = DRIVE;
    }
    if ((live & IN_CUE) && !in->cue_long && now - in->cue_at >= LONG_MS && n < INPUT_MAX) {
        in->cue_long = true;
        out[n++] = STOP;
    }
    if (enc) { in->delta += enc; in->enc_at = now; }
    /* 按下但未按满时转动，意图不明：吞掉这几格，也不再当作 SET_CUE。
     * 用原始电平判断，消抖期间就转也不会误跳曲。 */
    bool held = (in->stable | raw) & IN_PUSH;
    bool frame = (live & IN_PUSH) && now - in->push_at >= FRAME_HOLD_MS;
    if (!held) in->turned = false;
    while ((in->delta >= DETENT_COUNTS || in->delta <= -DETENT_COUNTS) && n < INPUT_MAX) {
        bool up = in->delta > 0;
        in->delta += up ? -DETENT_COUNTS : DETENT_COUNTS;
        if (held) in->turned = true;
        if (frame) out[n++] = up ? FRAME_PLUS : FRAME_MINUS;
        else if (!held) out[n++] = up ? NEXT : PREV;
    }
    /* 停在半格的残余计数不带进下一次转动。 */
    if (in->delta && now - in->enc_at >= ENC_IDLE_MS) in->delta = 0;
    return n;
}
