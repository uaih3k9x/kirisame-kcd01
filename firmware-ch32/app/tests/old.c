/* 把旧固件的协议实现原样编进来，改名后作对照。 */
#define panel_init old_panel_init
#define panel_rx old_panel_rx
#define panel_key old_panel_key
#define panel_online old_panel_online
#define panel_tick old_panel_tick
#define crc8 old_crc8
#include "../../../firmware/kcd.c"
static panel_t o;
void old_reset(void) { panel_init(&o); }
int old_rx(unsigned char c, unsigned now) { return panel_rx(&o, c, now); }
unsigned old_key(int a, unsigned now, char *out) { return (unsigned)panel_key(&o, (enum action)a, now, out); }
void old_get(unsigned v[8], const char *line[3]) {
    v[0] = o.player.pos; v[1] = o.player.total; v[2] = o.player.seq; v[3] = o.player.track;
    v[4] = o.player.state; v[5] = o.player.mode; v[6] = o.good; v[7] = o.bad;
    for (int i = 0; i < 3; i++) line[i] = o.line[i];
}
