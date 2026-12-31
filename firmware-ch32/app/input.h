/* 按键消抖、长短按和旋钮手势。时间由调用方按毫秒推进。 */
#ifndef KCD_INPUT_H
#define KCD_INPUT_H
#include "proto.h"
enum { DEBOUNCE_MS = 15, LONG_MS = 750, FRAME_HOLD_MS = 380, DETENT_COUNTS = 2, ENC_IDLE_MS = 200, INPUT_MAX = 8 };
/* 位序与 bsp.h 的 BSP_KEY_* 相同。 */
enum { IN_CUE = 1, IN_PLAY = 2, IN_TIME = 4, IN_MODE = 8, IN_TEXT = 16, IN_PUSH = 32 };
typedef struct {
    uint8_t count[6];
    uint8_t stable, muted;        /* muted：重连时已按住的键，松开前不产生动作 */
    bool turned, cue_long, mode_long;
    uint32_t cue_at, mode_at, push_at, enc_at;
    int delta;
} input_t;
void input_init(input_t *in);
void input_mute_held(input_t *in, uint8_t raw);
/* 每毫秒一次。enc 是本毫秒内编码器增量。动作写入 out，返回个数。 */
unsigned input_tick(input_t *in, uint8_t raw, int enc, uint32_t now, enum action out[INPUT_MAX]);
#endif
