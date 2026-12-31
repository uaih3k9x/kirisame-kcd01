/* 主机命令：一行一条，大写关键字加可选十进制参数。 */
#ifndef KCD_CONSOLE_H
#define KCD_CONSOLE_H
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    CMD_NONE, CMD_BAD, CMD_STATUS, CMD_GO, CMD_OFF, CMD_OK, CMD_NG, CMD_SKIP, CMD_RUN,
    CMD_BL, CMD_DIM, CMD_RESTART
} cmd_t;
typedef struct { char line[24]; uint8_t len; bool overflow; } console_t;
/* 收到完整一行才返回非 CMD_NONE。 */
cmd_t console_feed(console_t *c, uint8_t byte, uint32_t *arg);

/* 极简格式化，不依赖 printf。返回写入后的末尾指针，总在 end 之前停下并补 0。 */
char *put_str(char *p, const char *end, const char *s);
char *put_dec(char *p, const char *end, int32_t v);
char *put_hex(char *p, const char *end, uint32_t v);
#endif
