/* 打开显示供电的人工授权：长按 MODE，或由 LinkE 写 RAM 应答字。
 * 电脑端发 GO 是第三条路，在 main.c 里直接处理。 */
#ifndef KCD_AUTH_H
#define KCD_AUTH_H
#include <stdbool.h>
#include <stdint.h>

/* 必须先见到所有键都松开，再单独按住 want 满 hold_ms。
 * 这样脚被短接到地、悬空跳动、多键同按都不会触发。 */
enum { AUTH_HOLD_MS = 2000 };
typedef struct { bool released, holding; uint32_t since; } auth_hold_t;
bool auth_hold(auth_hold_t *h, uint8_t keys, uint8_t want, uint32_t now);

/* LinkE 授权：读出口令，算出应答字写回 RAM，再复位。只在启动时检查，所以写入后
 * 不论是人复位，还是内核被调试器扰动后异常复位，结果都一样。
 * 应答字留到 check 步骤用掉为止；用掉、写错、断电重启都会清零并换口令，
 * 因此残留值不会再次授权。 */
uint32_t auth_next(uint32_t challenge);
uint32_t auth_answer(uint32_t challenge);
/* ram_valid：RAM 内容可信，且本次不是断电重启。返回 true 表示已授权、尚未用掉。 */
bool auth_boot(uint32_t *challenge, uint32_t *answer, bool ram_valid);
void auth_void(uint32_t *challenge, uint32_t *answer);
#endif
