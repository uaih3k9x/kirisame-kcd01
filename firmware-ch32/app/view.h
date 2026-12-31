/* 界面状态：由链路、协议和本地设置算出屏、数码管、灯应显示什么。不碰硬件。 */
#ifndef KCD_VIEW_H
#define KCD_VIEW_H
#include "proto.h"
typedef enum { LINK_USB_OFF, LINK_SUSPENDED, LINK_CLOSED, LINK_OPEN } usb_link_t;
typedef enum {
    UI_DARK,        /* 未枚举或挂起：显示断电 */
    UI_NO_HOST,     /* 已枚举，主机程序没打开端口 */
    UI_NO_DATA,     /* 端口已开，还没有有效状态 */
    UI_BAD_DATA,    /* 只收到坏帧 */
    UI_STALE,       /* 主机在重复发送同一序号的旧状态 */
    UI_LOST,        /* 收过状态，之后超时 */
    UI_EMPTY,       /* 主机报告无盘 */
    UI_LIVE
} ui_t;
enum { NOTE_MS = 1150, BLINK_MS = 1400,
       SCROLL_HEAD_MS = 1000, SCROLL_TAIL_MS = 2000, SCROLL_PX_S = 35 };
/* 一行文字的滚动进度。内容一变就从头开始。 */
typedef struct { char key[MAX_LINE + 1]; uint32_t ms; } scroll_t;
typedef struct {
    bool remain;
    bool two_lines;               /* false：曲名加当前歌词；true：两行歌词 */
    const char *note;             /* 静态字符串或 NULL */
    uint32_t note_at;
    /* 用于发现变化并给出提示 */
    enum ack_status ack_seen;
    enum play_mode mode_seen;
    enum drive drive_seen;
    bool live_seen;
    scroll_t scroll[2];           /* 只在播放时推进 */
    uint32_t scroll_at;
} view_t;
typedef struct { char s[MAX_LINE + 1]; uint16_t color; int16_t x; } textline_t;
typedef struct {
    ui_t ui;
    textline_t row[2];
    uint16_t bar;                 /* 进度条宽度，像素 */
    uint8_t seg[8];
    bool cue, play, a, b;
} scene_t;
enum { COL_BG = 0x08a3, COL_BAR = 0x66b8, COL_NOTE = 0xfe6e, COL_TITLE = 0xbfdd,
       COL_STATUS = 0x9658, COL_MAIN = 0xc7fe, COL_SUB = 0x7513, COL_WARN = 0xfe6e };
void view_init(view_t *v);
void view_note(view_t *v, const char *text, uint32_t now);
ui_t view_state(const panel_t *p, usb_link_t link, uint32_t now);
void view_scene(view_t *v, const panel_t *p, usb_link_t link, bool disp_locked, uint32_t now, scene_t *out);
#endif
