#include "proto.h"
#include <string.h>

static const char digits[] = "0123456789ABCDEF";
static const char *const actions[ACTION_COUNT] = {
    "PLAY_PAUSE", "CUE", "SET_CUE", "PREV", "NEXT", "TIME", "MODE", "TEXT",
    "FRAME_PLUS", "FRAME_MINUS", "STOP", "DRIVE"
};

uint8_t crc8(const char *p, size_t n) {
    uint8_t c = 0;
    while (n--) {
        c ^= (uint8_t)*p++;
        for (unsigned j = 0; j < 8; j++) c = (uint8_t)((c << 1) ^ ((c & 128) ? 7 : 0));
    }
    return c;
}

void panel_init(panel_t *p) {
    memset(p, 0, sizeof *p);
    p->player.state = ST_EMPTY;
}

void panel_link_reset(panel_t *p) {
    memset(&p->player, 0, sizeof p->player);
    p->player.state = ST_EMPTY;
    memset(p->line, 0, sizeof p->line);
    p->drive = DRV_UNKNOWN;
    p->ack = NO_KEY;
    p->seen_state = p->expired = p->seen_bad = p->seen_stale = p->receiving = p->query = false;
    p->cand_run = 0;
    p->glyph_cp = 0;
    p->used = 0;
}

bool panel_online(const panel_t *p, uint32_t now) {
    return p->seen_state && !p->expired && now - p->last_state_ms < STATE_TTL_MS;
}

void panel_tick(panel_t *p, uint32_t now) {
    if (p->ack == PENDING && now - p->last_key_ms >= ACK_TTL_MS) p->ack = TIMED_OUT;
    /* 过期要锁定，否则 32 位毫秒回绕后旧状态会“复活”。 */
    if (p->seen_state && now - p->last_state_ms >= STATE_TTL_MS) p->expired = true;
    if (p->seen_bad && now - p->last_bad_ms >= STATE_TTL_MS) p->seen_bad = false;
    if (p->seen_stale && now - p->last_stale_ms >= STATE_TTL_MS) p->seen_stale = false;
}

size_t frame_build(char *out, size_t cap, const char *payload) {
    size_t n = strlen(payload);
    if (n > MAX_PAYLOAD || n + 6 > cap) return 0;
    uint8_t c = crc8(payload, n);
    out[0] = '@';
    memcpy(out + 1, payload, n);
    out[n + 1] = '*';
    out[n + 2] = digits[c >> 4];
    out[n + 3] = digits[c & 15];
    out[n + 4] = '\n';
    out[n + 5] = 0;
    return n + 5;
}

size_t panel_key(panel_t *p, enum action a, uint32_t now, char out[MAX_KEY_FRAME]) {
    if ((unsigned)a >= ACTION_COUNT) return 0;
    char s[MAX_KEY_FRAME];
    unsigned x = p->next_key++;
    size_t n = 0;
    s[n++] = 'K'; s[n++] = ',';
    if (x >= 100) s[n++] = digits[x / 100];
    if (x >= 10) s[n++] = digits[(x / 10) % 10];
    s[n++] = digits[x % 10]; s[n++] = ',';
    strcpy(s + n, actions[a]);
    p->last_key_ms = now;
    p->last_action = a;
    p->ack = PENDING;
    return frame_build(out, MAX_KEY_FRAME, s);
}

static int hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int number(const char *s, int limit) {
    int v = 0;
    if (!*s) return -1;
    while (*s) {
        if (*s < '0' || *s > '9') return -1;
        v = v * 10 + (*s++ - '0');
        if (v > limit) return -1;
    }
    return v;
}

static int index_of(const char *s, const char *const *names) {
    for (int i = 0; names[i]; i++) if (!strcmp(s, names[i])) return i;
    return -1;
}

/* 只接受完整的 Unicode 标量值。行缓冲是 C 字符串，所以拒绝 NUL。 */
static bool utf8(const uint8_t *s, size_t n) {
    for (size_t i = 0; i < n;) {
        unsigned c = s[i++];
        if (!c) return false;
        if (c < 128) continue;
        if (c < 194 || c > 244) return false;
        unsigned more = c < 224 ? 1 : c < 240 ? 2 : 3;
        if (n - i < more) return false;
        if ((c == 224 && s[i] < 160) || (c == 237 && s[i] >= 160) ||
            (c == 240 && s[i] < 144) || (c == 244 && s[i] >= 144)) return false;
        while (more--) if ((s[i++] & 192) != 128) return false;
    }
    return true;
}

/* 十六进制串解到 out，返回字节数，非法返回 -1。 */
static int unhex(const char *s, uint8_t *out, size_t cap) {
    size_t len = strlen(s);
    if (len % 2 || len > 2 * cap) return -1;
    for (size_t i = 0; i < len; i += 2) {
        int h = hex(s[i]), l = hex(s[i + 1]);
        if (h < 0 || l < 0) return -1;
        out[i / 2] = (uint8_t)(16 * h + l);
    }
    return (int)(len / 2);
}

enum verdict { BAD, GOOD, STALE };

/* USB 不会打乱字节，倒退的序号只可能来自主机重发旧帧或主机重启。
 * 前者丢弃；后者表现为连续递增的新序列，连续三帧即认定重启。
 * 超时后任何非重复序号都直接接受；重复序号永远不续命。 */
static bool state_in_order(panel_t *p, uint8_t seq, uint32_t now) {
    if (!p->seen_state) return true;
    uint8_t ahead = (uint8_t)(seq - p->player.seq);
    if (ahead == 0) return false;
    if (ahead < 128 || !panel_online(p, now)) return true;
    uint8_t step = (uint8_t)(seq - p->cand_seq);
    p->cand_run = p->cand_run && step > 0 && step < 128 ? (uint8_t)(p->cand_run + 1) : 1;
    p->cand_seq = seq;
    return p->cand_run >= RESYNC_RUN;
}

static enum verdict process(panel_t *p, uint32_t now) {
    if (p->used < 4) return BAD;
    size_t n = p->used - 3;
    char *s = p->rx;
    int h = hex(s[n + 1]), l = hex(s[n + 2]);
    if (s[n] != '*' || h < 0 || l < 0 || crc8(s, n) != 16 * h + l) return BAD;
    s[n] = 0;
    char *f[7] = {s};
    unsigned nf = 1;
    for (size_t i = 0; i < n; i++) if (s[i] == ',') {
        if (nf >= 7) return BAD;
        s[i] = 0; f[nf++] = s + i + 1;
    }
    if (nf < 2 || !f[0][0] || f[0][1]) return BAD;
    if (*s == 'G' && nf == 3) {
        uint32_t cp = 0;
        size_t len = strlen(f[1]);
        if (len < 2 || len > 6) return BAD;
        for (size_t i = 0; i < len; i++) {
            h = hex(f[1][i]);
            if (h < 0) return BAD;
            cp = cp * 16 + (uint32_t)h;
        }
        uint8_t bits[32];
        if (cp < 128 || cp > 0x10ffff || unhex(f[2], bits, 32) != 32) return BAD;
        memcpy(p->glyph, bits, 32);
        p->glyph_cp = cp;
        return GOOD;
    }
    int id = number(f[1], 255);
    if (id < 0) return BAD;
    if (*s == 'S' && nf == 7) {
        static const char *const states[] = {"PLAY", "PAUSE", "CUE", "STOP", "EMPTY", NULL};
        static const char *const modes[] = {"ALL", "ONE", "RND", NULL};
        int track = number(f[2], 99), pos = number(f[3], 449999), total = number(f[4], 449999);
        int st = index_of(f[5], states), md = index_of(f[6], modes);
        if (track < 0 || pos < 0 || total < 0 || st < 0 || md < 0) return BAD;
        if (!state_in_order(p, (uint8_t)id, now)) return STALE;
        p->player = (player_t){(uint32_t)pos, (uint32_t)total, (uint8_t)id, (uint8_t)track,
                               (enum player_state)st, (enum play_mode)md};
        p->last_state_ms = now;
        p->seen_state = true;
        p->expired = false;
        p->cand_run = 0;
        return GOOD;
    }
    if (*s == 'A' && nf == 3) {
        bool ok = !strcmp(f[2], "OK");
        if (!ok && strcmp(f[2], "ERR")) return BAD;
        panel_tick(p, now);
        if (p->ack == PENDING && id == (uint8_t)(p->next_key - 1))
            p->ack = ok ? ACCEPTED : REJECTED;
        return GOOD;
    }
    if (*s == 'L' && nf == 3 && id < 3) {
        uint8_t row[MAX_LINE];
        int len = unhex(f[2], row, sizeof row);
        if (len < 0 || !utf8(row, (size_t)len)) return BAD;
        memcpy(p->line[id], row, (size_t)len);
        p->line[id][len] = 0;
        return GOOD;
    }
    if (*s == 'D' && nf == 3) {
        static const char *const names[] = {"NONE", "A", "B", NULL};
        int d = index_of(f[2], names);
        if (d < 0) return BAD;
        p->drive = (enum drive)d;
        return GOOD;
    }
    if (*s == 'Q' && nf == 2) {
        p->query = true;
        p->query_seq = (uint8_t)id;
        return GOOD;
    }
    return BAD;
}

static void count_bad(panel_t *p, uint32_t now) {
    p->bad++;
    p->seen_bad = true;
    p->last_bad_ms = now;
}

bool panel_rx(panel_t *p, uint8_t byte, uint32_t now) {
    if (byte == '@') {
        if (p->receiving) count_bad(p, now);
        p->receiving = true;
        p->used = 0;
    } else if (p->receiving) {
        if (byte == '\n') {
            p->receiving = false;
            enum verdict v = process(p, now);
            if (v == GOOD) { p->good++; return true; }
            if (v == STALE) { p->stale++; p->seen_stale = true; p->last_stale_ms = now; }
            else count_bad(p, now);
        } else if (byte < 32 || byte > 126 || p->used >= MAX_PAYLOAD + 3) {
            p->receiving = false;
            count_bad(p, now);
        } else p->rx[p->used++] = (char)byte;
    }
    return false;
}
