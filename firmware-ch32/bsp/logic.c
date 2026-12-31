#include "logic.h"

uint32_t ring_used(const ring_t *r) { return r->head - r->tail; }
uint32_t ring_free(const ring_t *r) { return r->size - ring_used(r); }

bool ring_put(ring_t *r, const void *data, uint32_t n) {
    const uint8_t *p = data;
    uint32_t head = r->head;
    if (n > ring_free(r)) return false;
    for (uint32_t i = 0; i < n; i++) r->buf[(head + i) & (r->size - 1)] = p[i];
    __asm__ volatile("" ::: "memory");   /* 数据先于下标可见 */
    r->head = head + n;
    return true;
}

uint32_t ring_get(ring_t *r, void *data, uint32_t cap) {
    uint8_t *p = data;
    uint32_t tail = r->tail, n = r->head - tail;
    if (n > cap) n = cap;
    __asm__ volatile("" ::: "memory");
    for (uint32_t i = 0; i < n; i++) p[i] = r->buf[(tail + i) & (r->size - 1)];
    __asm__ volatile("" ::: "memory");
    r->tail = tail + n;
    return n;
}

static void fail(disp_fsm_t *d, bsp_lock_t why) {
    d->state = BSP_DISP_LOCKED;
    d->lock = why;
}

void disp_fsm_init(disp_fsm_t *d, bool died_in_ramp) {
    *d = (disp_fsm_t){ BSP_DISP_OFF, BSP_LOCK_NONE, 0 };
    if (died_in_ramp) fail(d, BSP_LOCK_RESET_IN_RAMP);
}

bool disp_fsm_request(disp_fsm_t *d, bool on, bool sag, uint32_t now) {
    if (d->state == BSP_DISP_LOCKED) return false;
    if (!on) {
        d->state = BSP_DISP_OFF;
        return true;
    }
    if (sag) {
        fail(d, BSP_LOCK_V33_LOW);
        return false;
    }
    if (d->state == BSP_DISP_OFF) {
        d->state = BSP_DISP_RAMP;
        d->since = now;
    }
    return true;
}

void disp_fsm_tick(disp_fsm_t *d, bool sag, uint32_t now) {
    if (d->state != BSP_DISP_RAMP && d->state != BSP_DISP_ON) return;
    if (sag) fail(d, BSP_LOCK_V33_LOW);
    else if (d->state == BSP_DISP_RAMP && now - d->since >= DISP_RAMP_MS) d->state = BSP_DISP_ON;
}

uint32_t traps_at_boot(uint32_t traps, bool auto_reset, uint32_t flags) {
    enum { POWER = 0x08000000, SOFT = 0x10000000 };
    const uint32_t watchdog = 0x60000000u;
    if (flags & POWER) return 0;
    if (flags & watchdog) return traps;
    return (flags & SOFT) && auto_reset ? traps : 0;
}
