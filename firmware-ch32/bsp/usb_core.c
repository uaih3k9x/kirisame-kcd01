#include "usb_core.h"
#include <stddef.h>
#include <string.h>

/* VID/PID 沿用沁恒 EVT SimulateCDC 示例，仅供自用样机，不能用于对外发行。 */
static const uint8_t device_desc[18] = {
    18, 1, 0x10, 0x01, 2, 0, 0, USB_EP0_SIZE,
    0x86, 0x1a, 0x0c, 0xfe, 0x01, 0x00, 1, 2, 3, 1
};
/* EP1 IN 中断（未使用，只为符合 CDC 规范），EP2 OUT / EP3 IN 批量。
 * 总线供电，声明 400 mA：估算 V_AON 240 mA + V33 60 mA，并低于 F1 的 500 mA。 */
static const uint8_t config_desc[67] = {
    9, 2, 67, 0, 2, 1, 0, 0x80, 200,
    9, 4, 0, 0, 1, 2, 2, 1, 0,
    5, 0x24, 0, 0x10, 0x01,
    5, 0x24, 1, 0, 1,
    4, 0x24, 2, 2,
    5, 0x24, 6, 0, 1,
    7, 5, 0x81, 3, 8, 0, 16,
    9, 4, 1, 0, 2, 0x0a, 0, 0, 0,
    7, 5, 0x02, 2, USB_BULK_SIZE, 0, 0,
    7, 5, 0x83, 2, USB_BULK_SIZE, 0, 0
};

void usb_core_reset(usb_core_t *u) {
    u->address = 0;
    u->address_pending = false;
    u->config = 0;
    u->dtr = false;
    u->halted = 0;
    u->halt_changed = 0;
    u->reset_endpoints = true;
    u->reply_len = 0;
    u->reply_zlp = false;
}

static usb_action_t send(usb_core_t *u, const uint8_t *p, uint16_t len, uint16_t want) {
    u->reply = p;
    u->reply_len = len < want ? len : want;
    u->reply_zlp = len < want && len % USB_EP0_SIZE == 0;
    return want ? USB_DATA_IN : USB_STATUS_IN;
}

static usb_action_t send_string(usb_core_t *u, uint8_t index, uint16_t want) {
    static const uint8_t lang[4] = { 4, 3, 0x09, 0x04 };
    const char *s;
    size_t n;
    if (index == 0) return send(u, lang, sizeof lang, want);
    if (index == 1) s = "KCD";
    else if (index == 2) s = "KCD-01 W1";
    else if (index == 3) s = u->serial;
    else return USB_STALL;
    n = strlen(s);
    u->scratch[0] = (uint8_t)(2 + 2 * n);
    u->scratch[1] = 3;
    for (size_t i = 0; i < n; i++) {
        u->scratch[2 + 2 * i] = (uint8_t)s[i];
        u->scratch[3 + 2 * i] = 0;
    }
    return send(u, u->scratch, u->scratch[0], want);
}

static uint8_t halt_bit(uint16_t endpoint) {
    switch (endpoint) {
    case 0x81: return 1;
    case 0x02: return 2;
    case 0x83: return 4;
    default:   return 0;
    }
}

static usb_action_t standard(usb_core_t *u, uint8_t type, uint8_t req,
                             uint16_t value, uint16_t index, uint16_t want) {
    uint8_t to = type & 0x1f, bit = to == 2 ? halt_bit(index) : 0;
    switch (req) {
    case 0:   /* GET_STATUS */
        if (type == 0x82 && !bit && (index & 0x7f)) return USB_STALL;
        u->scratch[0] = (u->halted & bit) != 0;
        u->scratch[1] = 0;
        return send(u, u->scratch, 2, want);
    case 1:   /* CLEAR_FEATURE */
    case 3:   /* SET_FEATURE；不支持远程唤醒 */
        if (value != 0 || !bit) return USB_STALL;
        u->halted = (uint8_t)(req == 3 ? u->halted | bit : u->halted & ~bit);
        u->halt_changed |= bit;
        return USB_STATUS_IN;
    case 5:   /* SET_ADDRESS */
        if (value > 127) return USB_STALL;
        u->address = (uint8_t)value;
        u->address_pending = true;
        return USB_STATUS_IN;
    case 6:   /* GET_DESCRIPTOR */
        if (value >> 8 == 1) return send(u, device_desc, sizeof device_desc, want);
        if (value == 0x0200) return send(u, config_desc, sizeof config_desc, want);
        if (value >> 8 == 3) return send_string(u, (uint8_t)value, want);
        return USB_STALL;
    case 8:   /* GET_CONFIGURATION */
        return send(u, &u->config, 1, want);
    case 9:   /* SET_CONFIGURATION */
        if (value > 1) return USB_STALL;
        u->config = (uint8_t)value;
        u->halted = 0;
        u->reset_endpoints = true;
        return USB_STATUS_IN;
    case 10:  /* GET_INTERFACE */
        u->scratch[0] = 0;
        return send(u, u->scratch, 1, want);
    case 11:  /* SET_INTERFACE */
        return value == 0 && index < 2 ? USB_STATUS_IN : USB_STALL;
    default:
        return USB_STALL;
    }
}

usb_action_t usb_core_setup(usb_core_t *u, const uint8_t s[8]) {
    uint16_t value = (uint16_t)(s[2] | s[3] << 8), index = (uint16_t)(s[4] | s[5] << 8);
    uint16_t want = (uint16_t)(s[6] | s[7] << 8);
    u->address_pending = false;
    u->reply_len = 0;
    u->reply_zlp = false;
    if ((s[0] & 0x60) == 0) return standard(u, s[0], s[1], value, index, want);
    if (s[0] == 0x21 && s[1] == 0x20) return want == 7 ? USB_DATA_OUT : USB_STALL;
    if (s[0] == 0xa1 && s[1] == 0x21) return send(u, u->line_coding, 7, want);
    if (s[0] == 0x21 && s[1] == 0x22) {   /* SET_CONTROL_LINE_STATE */
        u->dtr = value & 1;
        return USB_STATUS_IN;
    }
    if (s[0] == 0x21 && s[1] == 0x23) return USB_STATUS_IN;   /* SEND_BREAK，忽略 */
    return USB_STALL;
}

bool usb_core_data_out(usb_core_t *u, const uint8_t *data, uint16_t n) {
    if (n != 7) return false;
    memcpy(u->line_coding, data, 7);
    return true;
}
