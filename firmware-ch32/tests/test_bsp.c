#include "check.h"
#include "logic.h"
#include "usb_core.h"
#include <string.h>

static void ring_wraps_and_never_splits(void) {
    uint8_t mem[8], out[8];
    ring_t r = { mem, 8, 0xfffffffdu, 0xfffffffdu };   /* 下标本身也要能回绕 */
    CHECK(ring_put(&r, "abcdef", 6));
    CHECK(!ring_put(&r, "xyz", 3));
    CHECK(ring_used(&r) == 6);
    CHECK(ring_get(&r, out, 4) == 4 && !memcmp(out, "abcd", 4));
    CHECK(ring_put(&r, "ghijkl", 6));
    CHECK(ring_free(&r) == 0);
    CHECK(ring_get(&r, out, 8) == 8 && !memcmp(out, "efghijkl", 8));
    CHECK(ring_get(&r, out, 8) == 0);
}

static void display_ramps_then_locks(void) {
    disp_fsm_t d;
    uint32_t t = 0xffffffc0u;   /* 毫秒计数回绕 */
    disp_fsm_init(&d, false);
    CHECK(disp_fsm_request(&d, true, false, t) && d.state == BSP_DISP_RAMP);
    disp_fsm_tick(&d, false, t + 99);
    CHECK(d.state == BSP_DISP_RAMP);
    disp_fsm_tick(&d, false, t + 100);
    CHECK(d.state == BSP_DISP_ON);
    disp_fsm_tick(&d, true, t + 101);
    CHECK(d.state == BSP_DISP_LOCKED && d.lock == BSP_LOCK_V33_LOW);
    CHECK(!disp_fsm_request(&d, true, false, t + 5000));
    CHECK(!disp_fsm_request(&d, false, false, t + 5000));
    CHECK(d.state == BSP_DISP_LOCKED);

    disp_fsm_init(&d, false);
    CHECK(!disp_fsm_request(&d, true, true, 0) && d.lock == BSP_LOCK_V33_LOW);
    disp_fsm_init(&d, false);
    disp_fsm_tick(&d, true, 1);          /* 没开显示时的跌落不算显示故障 */
    CHECK(d.state == BSP_DISP_OFF);
    disp_fsm_init(&d, true);
    CHECK(!disp_fsm_request(&d, true, false, 0) && d.lock == BSP_LOCK_RESET_IN_RAMP);
}

static usb_core_t u;
static usb_action_t setup(int type, int req, int value, int index, int len) {
    uint8_t s[8] = { (uint8_t)type, (uint8_t)req, (uint8_t)value, (uint8_t)(value >> 8),
                     (uint8_t)index, (uint8_t)(index >> 8), (uint8_t)len, (uint8_t)(len >> 8) };
    return usb_core_setup(&u, s);
}

static void descriptors_are_consistent(void) {
    unsigned pos = 0, interfaces = 0, endpoints = 0;
    CHECK(setup(0x80, 6, 0x0100, 0, 64) == USB_DATA_IN && u.reply_len == 18 && !u.reply_zlp);
    CHECK(setup(0x80, 6, 0x0100, 0, 8) == USB_DATA_IN && u.reply_len == 8);
    CHECK(setup(0x80, 6, 0x0200, 0, 9) == USB_DATA_IN && u.reply_len == 9);
    CHECK(setup(0x80, 6, 0x0200, 0, 255) == USB_DATA_IN && u.reply_len == 67);
    CHECK((u.reply[2] | u.reply[3] << 8) == u.reply_len);
    while (pos < u.reply_len) {
        const uint8_t *d = u.reply + pos;
        CHECK(d[0] >= 2 && pos + d[0] <= u.reply_len);
        if (d[1] == 4) interfaces++;
        if (d[1] == 5) endpoints++;
        pos += d[0];
    }
    CHECK(pos == u.reply_len && interfaces == u.reply[4] && endpoints == 3);
    CHECK(setup(0x80, 6, 0x0600, 0, 10) == USB_STALL);   /* 全速设备没有限定描述符 */
    CHECK(setup(0x80, 6, 0x0301, 0x409, 255) == USB_DATA_IN);
    CHECK(u.reply_len == 8 && u.reply[0] == 8 && u.reply[2] == 'K');
    CHECK(setup(0x80, 6, 0x0303, 0x409, 255) == USB_DATA_IN && u.reply_len == 2 + 2 * 16);
    CHECK(setup(0x80, 6, 0x0304, 0x409, 255) == USB_STALL);
}

static void control_requests(void) {
    static const uint8_t coding[7] = { 0, 0xc2, 1, 0, 0, 0, 8 };
    CHECK(setup(0x00, 5, 42, 0, 0) == USB_STATUS_IN && u.address_pending && u.address == 42);
    CHECK(setup(0x80, 0, 0, 0, 2) == USB_DATA_IN && !u.address_pending);
    u.reset_endpoints = false;
    CHECK(setup(0x00, 9, 1, 0, 0) == USB_STATUS_IN && u.config == 1 && u.reset_endpoints);
    CHECK(setup(0x00, 9, 2, 0, 0) == USB_STALL && u.config == 1);
    CHECK(setup(0x80, 8, 0, 0, 1) == USB_DATA_IN && u.reply[0] == 1);

    CHECK(setup(0x02, 3, 0, 0x83, 0) == USB_STATUS_IN && u.halted == 4 && u.halt_changed == 4);
    CHECK(setup(0x82, 0, 0, 0x83, 2) == USB_DATA_IN && u.reply[0] == 1);
    CHECK(setup(0x82, 0, 0, 0x02, 2) == USB_DATA_IN && u.reply[0] == 0);
    CHECK(setup(0x02, 1, 0, 0x83, 0) == USB_STATUS_IN && u.halted == 0);
    CHECK(setup(0x02, 3, 0, 0x85, 0) == USB_STALL);

    CHECK(setup(0x21, 0x22, 3, 0, 0) == USB_STATUS_IN && u.dtr);
    CHECK(setup(0x21, 0x22, 2, 0, 0) == USB_STATUS_IN && !u.dtr);
    CHECK(setup(0x21, 0x20, 0, 0, 7) == USB_DATA_OUT && usb_core_data_out(&u, coding, 7));
    CHECK(setup(0xa1, 0x21, 0, 0, 7) == USB_DATA_IN && !memcmp(u.reply, coding, 7));
    CHECK(!usb_core_data_out(&u, coding, 6));
    CHECK(setup(0x21, 0x99, 0, 0, 0) == USB_STALL);
    CHECK(setup(0xc0, 1, 0, 0, 4) == USB_STALL);

    usb_core_reset(&u);
    CHECK(u.config == 0 && !u.dtr && !memcmp(u.line_coding, coding, 7) && u.serial[0] == 'K');
}

int main(void) {
    strcpy(u.serial, "KCD0123456789ABC");
    ring_wraps_and_never_splits();
    display_ramps_then_locks();
    descriptors_are_consistent();
    control_requests();
    puts("bsp 逻辑测试通过");
    return 0;
}
