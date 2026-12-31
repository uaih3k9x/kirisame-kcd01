#include "auth.h"

bool auth_hold(auth_hold_t *h, uint8_t keys, uint8_t want, uint32_t now) {
    if (keys == 0) {
        h->released = true;
        h->holding = false;
        return false;
    }
    if (keys != want || !h->released) {
        h->released = false;
        h->holding = false;
        return false;
    }
    if (!h->holding) {
        h->holding = true;
        h->since = now;
        return false;
    }
    if (now - h->since < AUTH_HOLD_MS) return false;
    h->released = false;
    h->holding = false;
    return true;
}

uint32_t auth_next(uint32_t challenge) {
    challenge = challenge * 1664525u + 1013904223u;     /* 满周期，相邻两次必不相同 */
    return challenge ? challenge : 1;
}

uint32_t auth_answer(uint32_t challenge) {
    uint32_t a = challenge ^ 0x474f4f4bu;               /* "GOOK"，只防误触，不防人 */
    return a ? a : 1;                                   /* 0 表示没有应答 */
}

void auth_void(uint32_t *challenge, uint32_t *answer) {
    *answer = 0;
    *challenge = auth_next(*challenge);
}

bool auth_boot(uint32_t *challenge, uint32_t *answer, bool ram_valid) {
    if (ram_valid && *answer == auth_answer(*challenge)) return true;
    auth_void(challenge, answer);
    return false;
}
