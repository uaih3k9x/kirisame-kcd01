/* 供 test_bridge_compat.py 加载的最小包装。 */
#include "proto.h"
static panel_t p;
static char wire[MAX_KEY_FRAME];
void probe_reset(void) { panel_init(&p); }
const char *probe_key(int a, uint32_t now) { return panel_key(&p, (enum action)a, now, wire) ? wire : 0; }
int probe_rx(const uint8_t *s, int n, uint32_t now) { int g = 0; while (n--) g += panel_rx(&p, *s++, now); return g; }
const char *probe_row(int i) { return p.line[i]; }
int probe_get(int what) {
    switch (what) {
    case 0: return (int)p.ack;
    case 1: return (int)p.player.state;
    case 2: return (int)p.player.mode;
    case 3: return p.player.track;
    case 4: return (int)p.player.pos;
    case 5: return (int)p.bad;
    case 6: return (int)p.stale;
    default: return (int)p.good;
    }
}
