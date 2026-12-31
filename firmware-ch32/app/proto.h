/* 面板协议。v1 的 K/A/S/L 帧与旧固件逐字节一致；D/G/Q/R/I 是新增帧。
 * 与硬件无关，不分配内存，不调用 bsp。 */
#ifndef KCD_PROTO_H
#define KCD_PROTO_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum action { PLAY_PAUSE, CUE, SET_CUE, PREV, NEXT, TIME, MODE, TEXT,
              FRAME_PLUS, FRAME_MINUS, STOP, DRIVE, ACTION_COUNT };
enum player_state { ST_PLAY, ST_PAUSE, ST_CUE, ST_STOP, ST_EMPTY };
enum play_mode { MD_ALL, MD_ONE, MD_RND };
enum ack_status { NO_KEY, PENDING, ACCEPTED, REJECTED, TIMED_OUT };
enum drive { DRV_UNKNOWN, DRV_A, DRV_B };
enum { MAX_PAYLOAD = 192, MAX_LINE = 90, MAX_KEY_FRAME = 24, MAX_INFO_FRAME = 120 };
enum { STATE_TTL_MS = 1500, ACK_TTL_MS = 500, RESYNC_RUN = 3 };

typedef struct {
    uint32_t pos, total;          /* 单位 1/75 秒 */
    uint8_t seq, track;
    enum player_state state;
    enum play_mode mode;
} player_t;

typedef struct {
    player_t player;
    char line[3][MAX_LINE + 1];   /* 标题、当前句、下一句 */
    enum drive drive;
    uint32_t last_state_ms, last_key_ms, last_bad_ms, last_stale_ms;
    uint32_t good, bad, stale;    /* stale：校验正确但序号重复或倒退的 S */
    enum ack_status ack;
    enum action last_action;
    uint8_t next_key;
    bool seen_state, expired, seen_bad, seen_stale;
    uint8_t cand_seq, cand_run;   /* 主机重启后序号归零，用连续帧重新同步 */
    /* 以下两项由调用方取走后清零。每收一个字节最多完成一帧。 */
    bool query; uint8_t query_seq;
    uint32_t glyph_cp; uint8_t glyph[32];
    char rx[MAX_PAYLOAD + 4];
    unsigned used;
    bool receiving;
} panel_t;

uint8_t crc8(const char *p, size_t n);
void panel_init(panel_t *p);
/* 端口断开、挂起后调用：丢弃播放状态、文字和半帧，保留计数与按键序号。 */
void panel_link_reset(panel_t *p);
/* 每收到一条有效且被采纳的帧返回一次 true。 */
bool panel_rx(panel_t *p, uint8_t byte, uint32_t now);
size_t panel_key(panel_t *p, enum action a, uint32_t now, char out[MAX_KEY_FRAME]);
bool panel_online(const panel_t *p, uint32_t now);
void panel_tick(panel_t *p, uint32_t now);
/* 组帧：@payload*HH\n。放不下返回 0。 */
size_t frame_build(char *out, size_t cap, const char *payload);
#endif
