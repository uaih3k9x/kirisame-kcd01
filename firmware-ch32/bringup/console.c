#include "console.h"
#include <string.h>

static const struct { const char *word; cmd_t cmd; bool has_arg; uint32_t max; } table[] = {
    { "STATUS", CMD_STATUS, false, 0 }, { "GO", CMD_GO, false, 0 },
    { "OFF", CMD_OFF, false, 0 },       { "OK", CMD_OK, true, 15 },
    { "NG", CMD_NG, true, 15 },         { "SKIP", CMD_SKIP, true, 15 },
    { "RUN", CMD_RUN, true, 15 },
    { "BL", CMD_BL, true, 255 },        { "DIM", CMD_DIM, true, 15 },
    { "RESTART", CMD_RESTART, false, 0 },
};

static cmd_t parse(char *s, uint32_t *arg) {
    char *num = strchr(s, ' ');
    uint32_t v = 0;
    if (num) {
        *num++ = 0;
        if (!*num) return CMD_BAD;
        for (; *num; num++) {
            if (*num < '0' || *num > '9' || v > 1000) return CMD_BAD;
            v = v * 10 + (uint32_t)(*num - '0');
        }
        num = s;   /* 只表示“有参数” */
    }
    for (unsigned i = 0; i < sizeof table / sizeof *table; i++) {
        if (strcmp(s, table[i].word)) continue;
        if (table[i].has_arg != (num != NULL) || v > table[i].max) return CMD_BAD;
        *arg = v;
        return table[i].cmd;
    }
    return CMD_BAD;
}

cmd_t console_feed(console_t *c, uint8_t byte, uint32_t *arg) {
    if (byte != '\n' && byte != '\r') {
        if (c->len < sizeof c->line - 1) c->line[c->len++] = (char)byte;
        else c->overflow = true;
        return CMD_NONE;
    }
    if (!c->len) return CMD_NONE;
    c->line[c->len] = 0;
    cmd_t cmd = c->overflow ? CMD_BAD : parse(c->line, arg);
    c->len = 0;
    c->overflow = false;
    return cmd;
}

char *put_str(char *p, const char *end, const char *s) {
    while (*s && p < end - 1) *p++ = *s++;
    *p = 0;
    return p;
}

char *put_dec(char *p, const char *end, int32_t v) {
    char tmp[12];
    unsigned n = sizeof tmp;
    uint32_t u = v < 0 ? 0u - (uint32_t)v : (uint32_t)v;
    tmp[--n] = 0;
    do tmp[--n] = (char)('0' + u % 10); while (u /= 10);
    if (v < 0) tmp[--n] = '-';
    return put_str(p, end, tmp + n);
}

char *put_hex(char *p, const char *end, uint32_t v) {
    char tmp[9];
    for (int i = 7; i >= 0; i--, v >>= 4) tmp[i] = "0123456789abcdef"[v & 15];
    tmp[8] = 0;
    return put_str(p, end, tmp);
}
