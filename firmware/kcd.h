#ifndef KCD_H
#define KCD_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum action { PLAY_PAUSE, CUE, SET_CUE, PREV, NEXT, TIME, MODE, TEXT,
              FRAME_PLUS, FRAME_MINUS, STOP, DRIVE, ACTION_COUNT };
enum player_state { ST_PLAY, ST_PAUSE, ST_CUE, ST_STOP, ST_EMPTY };
enum play_mode { MD_ALL, MD_ONE, MD_RND };
enum ack_status { NO_KEY, PENDING, ACCEPTED, REJECTED, TIMED_OUT };
enum { MAX_PAYLOAD=192, MAX_LINE=90, MAX_KEY_FRAME=24 };
typedef struct {
    uint32_t pos, total;
    uint8_t seq, track;
    enum player_state state;
    enum play_mode mode;
} player_t;
typedef struct {
    player_t player;
    char line[3][MAX_LINE+1];
    uint32_t last_state_ms, last_key_ms;
    uint32_t good, bad;
    enum ack_status ack;
    uint8_t next_key;
    bool seen_state;
    char rx[MAX_PAYLOAD+4];
    unsigned used;
    bool receiving;
} panel_t;

uint8_t crc8(const char *p, size_t n);
void panel_init(panel_t *p);
/* True once per valid complete host frame. */
bool panel_rx(panel_t *p, uint8_t byte, uint32_t now);
size_t panel_key(panel_t *p, enum action a, uint32_t now, char out[MAX_KEY_FRAME]);
bool panel_online(const panel_t *p, uint32_t now);
void panel_tick(panel_t *p, uint32_t now);
#endif
