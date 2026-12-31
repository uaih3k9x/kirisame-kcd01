/* 体检结果块。固定放在 RAM 0x20000040，紧跟 bsp 的 64 字节保留区。
 * tools/kcdcheck.py 按同一布局解码；改字段必须同时提高 REPORT_VERSION。 */
#ifndef KCD_REPORT_H
#define KCD_REPORT_H
#include <stddef.h>
#include <stdint.h>

enum { REPORT_MAGIC = 0x3144434b /* "KCD1" */, REPORT_VERSION = 2, REPORT_STEPS = 16 };

typedef enum {
    ST_PENDING, ST_RUNNING, ST_PASS, ST_FAIL,
    ST_CONFIRM,   /* 固件已执行，等人眼或仪表确认 */
    ST_SKIP
} step_status_t;

/* 编号同时用于串口协议和结果块，只能往后加。 */
typedef enum {
    STEP_LAMP, STEP_CLOCK, STEP_VDD, STEP_USB, STEP_CHECK, STEP_POWER, STEP_LCD,
    STEP_DIGITS, STEP_KEYS, STEP_ENCODER, STEP_LAMPS, STEP_COUNT
} step_id_t;

/* 失败或跳过的原因。按键步骤失败时 detail 改为缺失按键的位图加 0x100。 */
typedef enum {
    WHY_NONE, WHY_TIMEOUT, WHY_HSI, WHY_NO_PLL, WHY_VDD_RANGE, WHY_USB_CLOCK,
    WHY_NO_ENUM, WHY_NOT_AUTHORIZED, WHY_V33_LOW, WHY_RESET_IN_RAMP, WHY_DISPLAY_OFF,
    WHY_BUS, WHY_CRASHED, WHY_REJECTED, WHY_ONE_DIRECTION, WHY_NO_MOTION,
    WHY_NOT_FITTED,
    WHY_KEYS_MISSING = 0x100
} why_t;

typedef struct {
    uint32_t magic;
    uint16_t version, size;
    uint32_t uptime_ms;        /* 持续增长说明固件活着 */
    uint32_t boots;
    uint32_t reset_flags;      /* RCC_RSTSCKR 高 8 位所在的原值 */
    uint32_t hclk_hz;
    uint32_t vdd_mv;
    int32_t encoder;
    uint32_t crashed_steps;    /* 位图：曾在该步骤进异常 */
    uint32_t challenge;        /* 授权口令，见 auth.h */
    uint32_t answer;           /* 由 LinkE 写入应答字，地址 0x20000068 */
    uint8_t clock, current, finished, display;
    uint8_t lock, keys_seen, usb, ram_mode;   /* usb：bit0 已启动，bit1 已枚举，bit2 已打开 */
    uint8_t status[REPORT_STEPS];
    uint16_t detail[REPORT_STEPS];
} report_t;
_Static_assert(sizeof(report_t) == 100, "布局变了：同步 kcdcheck.py 并提高 REPORT_VERSION");
_Static_assert(offsetof(report_t, answer) == 40, "应答字地址变了：同步脚本和 README");
#endif
