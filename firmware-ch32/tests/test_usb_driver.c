/* 把 bsp_usb.c 接到假寄存器上，扮演主机走枚举和收发，检查同步位、应答和分包。 */
#include "check.h"
#include <stdint.h>
#include <string.h>

/* 用同名宏顶替沁恒头文件；ch32v30x_usb.h 仍用原文件里的位定义。 */
#define KCD_BSP_PRIVATE_H
#include "bsp.h"
typedef struct {
    volatile uint8_t BASE_CTRL, UDEV_CTRL, INT_EN, DEV_ADDR, MIS_ST, INT_FG, INT_ST, UEP4_1_MOD, UEP2_3_MOD;
    volatile uint16_t RX_LEN, UEP0_TX_LEN, UEP1_TX_LEN, UEP3_TX_LEN;
    volatile uint32_t UEP0_DMA, UEP1_DMA, UEP2_DMA, UEP3_DMA;
    volatile uint8_t UEP0_TX_CTRL, UEP0_RX_CTRL, UEP1_TX_CTRL, UEP2_RX_CTRL, UEP3_TX_CTRL;
} usb_regs_t;
static usb_regs_t regs;
static struct { volatile uint32_t AHBPCENR; } rcc;
static const uint32_t fake_uid[3] = { 0x12345678, 0, 0 };
#define USBFSD (&regs)
#define RCC (&rcc)
#define RCC_OTGFSEN 0x1000
#define USBFS_IRQn 83
#define CHIP_UID fake_uid
static bool irq_on;
static bsp_clock_t fake_clock;
static void bsp_irq_enable(unsigned n) { (void)n; irq_on = true; }
static void bsp_irq_disable(unsigned n) { (void)n; irq_on = false; }
bsp_clock_t bsp_clock(void) { return fake_clock; }
void bsp_delay_ms(uint32_t ms) { (void)ms; }
void bsp_usbfs(void);
#define interrupt used
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"
#include "../bsp/bsp_usb.c"
#undef interrupt

static void irq(uint8_t token, uint8_t ep, bool tog) {
    CHECK(irq_on);
    regs.INT_FG = USBFS_UIF_TRANSFER;
    regs.INT_ST = (uint8_t)(token | ep | (tog ? USBFS_UIS_TOG_OK : 0));
    bsp_usbfs();
}
static uint8_t res(uint8_t ctrl) { return ctrl & 3; }

/* 返回收到的字节数，-1 表示 STALL。 */
static int control(uint8_t type, uint8_t req, uint16_t value, uint16_t index, uint16_t len, uint8_t *data) {
    uint8_t s[8] = { type, req, (uint8_t)value, (uint8_t)(value >> 8), (uint8_t)index,
                     (uint8_t)(index >> 8), (uint8_t)len, (uint8_t)(len >> 8) };
    bool data1 = true;
    int got = 0;
    memcpy(ep0, s, 8);
    irq(USBFS_UIS_TOKEN_SETUP, 0, true);
    if (res(regs.UEP0_TX_CTRL) == USBFS_UEP_T_RES_STALL) return -1;
    if (!(type & 0x80)) {
        if (len) {
            CHECK(res(regs.UEP0_RX_CTRL) == USBFS_UEP_R_RES_ACK && (regs.UEP0_RX_CTRL & USBFS_UEP_R_TOG));
            CHECK(res(regs.UEP0_TX_CTRL) == USBFS_UEP_T_RES_NAK);
            memcpy(ep0, data, len);
            regs.RX_LEN = len;
            irq(USBFS_UIS_TOKEN_OUT, 0, true);
            if (res(regs.UEP0_TX_CTRL) == USBFS_UEP_T_RES_STALL) return -1;
        }
        CHECK(res(regs.UEP0_TX_CTRL) == USBFS_UEP_T_RES_ACK && regs.UEP0_TX_LEN == 0);
        CHECK(regs.UEP0_TX_CTRL & USBFS_UEP_T_TOG);     /* 状态阶段总是 DATA1 */
        irq(USBFS_UIS_TOKEN_IN, 0, true);
        return 0;
    }
    for (;;) {
        uint16_t n = regs.UEP0_TX_LEN;
        CHECK(res(regs.UEP0_TX_CTRL) == USBFS_UEP_T_RES_ACK && n <= 64);
        CHECK(!!(regs.UEP0_TX_CTRL & USBFS_UEP_T_TOG) == data1);
        memcpy(data + got, ep0, n);
        got += n;
        data1 = !data1;
        irq(USBFS_UIS_TOKEN_IN, 0, true);
        if (n < 64 || got >= len) break;
    }
    CHECK(res(regs.UEP0_RX_CTRL) == USBFS_UEP_R_RES_ACK && (regs.UEP0_RX_CTRL & USBFS_UEP_R_TOG));
    regs.RX_LEN = 0;
    irq(USBFS_UIS_TOKEN_OUT, 0, true);
    CHECK(res(regs.UEP0_TX_CTRL) == USBFS_UEP_T_RES_NAK);
    return got;
}

static void bus_reset(void) {
    regs.INT_FG = USBFS_UIF_BUS_RST;
    bsp_usbfs();
    CHECK(regs.DEV_ADDR == 0 && !bsp_usb_configured());
}

static void enumerate(void) {
    uint8_t d[256];
    bus_reset();
    CHECK(control(0x80, 6, 0x0100, 0, 64, d) == 18);
    CHECK(control(0x00, 5, 9, 0, 0, d) == 0 && regs.DEV_ADDR == 9);
    CHECK(control(0x80, 6, 0x0200, 0, 255, d) == 67 && d[66] == 0);   /* 64 + 3 两包 */
    CHECK(control(0x80, 6, 0x0303, 0x409, 255, d) == 24 && d[2] == 'K' && d[8] == '1');
    CHECK(control(0x80, 6, 0x0600, 0, 10, d) == -1);
    CHECK(control(0x00, 9, 1, 0, 0, d) == 0 && bsp_usb_configured() && !bsp_usb_open());
    CHECK(control(0x21, 0x20, 0, 0, 7, (uint8_t[]){ 0, 0x10, 0x0e, 0, 0, 0, 8 }) == 0);
    CHECK(control(0xa1, 0x21, 0, 0, 7, d) == 7 && d[1] == 0x10);
    CHECK(control(0x21, 0x22, 1, 0, 0, d) == 0 && bsp_usb_open());
}

static bool tx_tog;
static int bulk_in(uint8_t *out) {          /* 主机轮询一次；NAK 返回 -1 */
    uint16_t n = regs.UEP3_TX_LEN;
    if (res(regs.UEP3_TX_CTRL) != USBFS_UEP_T_RES_ACK) return -1;
    CHECK(!!(regs.UEP3_TX_CTRL & USBFS_UEP_T_TOG) == tx_tog);
    tx_tog = !tx_tog;
    memcpy(out, ep3, n);
    irq(USBFS_UIS_TOKEN_IN, 3, true);
    return n;
}
static bool rx_tog;
static bool bulk_out(const void *p, uint16_t n, bool repeat) {
    if (res(regs.UEP2_RX_CTRL) != USBFS_UEP_R_RES_ACK) return false;
    bool ok = !!(regs.UEP2_RX_CTRL & USBFS_UEP_R_TOG) == rx_tog;
    CHECK(ok != repeat);
    memcpy(ep2, p, n);
    regs.RX_LEN = n;
    irq(USBFS_UIS_TOKEN_OUT, 2, ok);
    if (ok) rx_tog = !rx_tog;
    return true;
}

static void bulk(void) {
    uint8_t in[64], big[2048], back[600];
    tx_tog = rx_tog = false;
    CHECK(bulk_in(in) == -1);
    for (unsigned i = 0; i < sizeof big; i++) big[i] = (uint8_t)(i * 7);
    CHECK(bsp_usb_write(big, 128) == 128);
    CHECK(bulk_in(in) == 64 && !memcmp(in, big, 64));
    CHECK(bulk_in(in) == 64 && !memcmp(in, big + 64, 64));
    CHECK(bulk_in(in) == 0 && bulk_in(in) == -1);       /* 满包结尾要补零长度包 */
    CHECK(bsp_usb_write(big, 2048) == 2048);            /* 其中 64 字节已进端点 */
    CHECK(bsp_usb_write(big, 65) == 0);                 /* 放不下就整块拒绝 */
    for (int i = 0; i < 32; i++) CHECK(bulk_in(in) == 64 && !memcmp(in, big + 64 * i, 64));
    CHECK(bulk_in(in) == 0);

    CHECK(bulk_out("hello", 5, false));
    rx_tog = !rx_tog;                                   /* 主机没收到 ACK，重发同一包 */
    CHECK(bulk_out("hello", 5, true));
    rx_tog = !rx_tog;
    CHECK(bsp_usb_read(back, sizeof back) == 5 && !memcmp(back, "hello", 5));
    int sent = 0;
    while (bulk_out(big + 64 * sent, 64, false)) sent++;
    CHECK(sent == 8);                                   /* 512 字节满，之后回 NAK */
    CHECK(bsp_usb_read(back, 63) == 63);
    CHECK(res(regs.UEP2_RX_CTRL) == USBFS_UEP_R_RES_NAK);
    CHECK(bsp_usb_read(back + 63, 1) == 1 && !memcmp(back, big, 64));
    CHECK(bulk_out("x", 1, false));
    CHECK(bsp_usb_read(back, sizeof back) == 449 && back[448] == 'x');
}

static void interruptions(void) {
    uint8_t in[64], d[8];
    CHECK(bsp_usb_write("stale", 5) == 5);
    enumerate();                                        /* 传到一半被总线复位 */
    tx_tog = rx_tog = false;
    CHECK(bulk_in(in) == -1);
    CHECK(bsp_usb_write("new", 3) == 3 && bulk_in(in) == 3 && !memcmp(in, "new", 3));

    CHECK(control(0x02, 3, 0, 0x83, 0, d) == 0);
    CHECK(res(regs.UEP3_TX_CTRL) == USBFS_UEP_T_RES_STALL);
    CHECK(bsp_usb_write("held", 4) == 4 && res(regs.UEP3_TX_CTRL) == USBFS_UEP_T_RES_STALL);
    CHECK(control(0x02, 1, 0, 0x83, 0, d) == 0);
    tx_tog = false;                                     /* 清除 HALT 后回到 DATA0 */
    CHECK(bulk_in(in) == 4 && !memcmp(in, "held", 4));

    regs.INT_FG = USBFS_UIF_SUSPEND;
    regs.MIS_ST = USBFS_UMS_SUSPEND;
    bsp_usbfs();
    CHECK(bsp_usb_suspended() && !bsp_usb_open() && bsp_usb_write("a", 1) == 0);
    regs.INT_FG = USBFS_UIF_SUSPEND;
    regs.MIS_ST = 0;
    bsp_usbfs();
    CHECK(bsp_usb_open());
}

int main(void) {
    fake_clock = BSP_CLK_HSI_RAW;
    CHECK(!bsp_usb_start());
    fake_clock = BSP_CLK_HSE;
    CHECK(bsp_usb_start() && regs.BASE_CTRL == 0x29 && irq_on);
    enumerate();
    bulk();
    interruptions();
    puts("USB 驱动测试通过");
    return 0;
}
