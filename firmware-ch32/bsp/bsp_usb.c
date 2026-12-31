/* USBFS 设备驱动。初始化顺序与端点模式取自沁恒 EVT
 * EXAM/USB/USBFS/DEVICE/SimulateCDC，寄存器语义见 RM 第 23 章。
 * 与 EVT 不同：时钟用 PLLCLK 经 USBPRE 分频，不用 USBHS PHY 的 PLL；
 * OUT 端点检查 TOG_OK，丢弃主机重传的重复包。 */
#include <string.h>
#include "bsp_private.h"
#include "ch32v30x_usb.h"
#include "logic.h"
#include "usb_core.h"

#ifndef CHIP_UID
#define CHIP_UID ((const volatile uint32_t *)0x1ffff7e8u)
#endif

__attribute__((aligned(4))) static uint8_t ep0[64], ep1[8], ep2[64], ep3[64];
static usb_core_t core = { .line_coding = { 0x00, 0xc2, 0x01, 0, 0, 0, 8 } };
static uint8_t rx_mem[512], tx_mem[2048];
static ring_t rx = { rx_mem, sizeof rx_mem, 0, 0 }, tx = { tx_mem, sizeof tx_mem, 0, 0 };
static volatile bool started, suspended, tx_busy, tx_zlp, rx_paused;
static bool ep0_out;                    /* 正在等数据阶段的 OUT 包 */

static void set_tx(volatile uint8_t *ctrl, uint8_t res) {
    *ctrl = (uint8_t)((*ctrl & ~USBFS_UEP_T_RES_MASK) | res);
}

/* 以下四个函数只在 USB 中断里，或 USB 中断关闭时调用。 */
static void tx_pump(void) {
    uint32_t n;
    if (tx_busy || !core.config || (core.halted & 4)) return;
    n = ring_get(&tx, ep3, sizeof ep3);
    if (!n && !tx_zlp) return;
    tx_zlp = n == sizeof ep3;           /* 满包之后若无后续数据，要补零长度包 */
    tx_busy = true;
    USBFSD->UEP3_TX_LEN = (uint16_t)n;
    set_tx(&USBFSD->UEP3_TX_CTRL, USBFS_UEP_T_RES_ACK);
}

static void rx_resume(void) {
    rx_paused = ring_free(&rx) < sizeof ep2;
    if (core.halted & 2) return;
    USBFSD->UEP2_RX_CTRL = (uint8_t)((USBFSD->UEP2_RX_CTRL & ~USBFS_UEP_R_RES_MASK) |
                                    (rx_paused ? USBFS_UEP_R_RES_NAK : USBFS_UEP_R_RES_ACK));
}

static void endpoints_reset(void) {
    core.reset_endpoints = false;
    USBFSD->UEP1_TX_CTRL = USBFS_UEP_T_RES_NAK;
    USBFSD->UEP3_TX_CTRL = USBFS_UEP_T_RES_NAK;
    USBFSD->UEP2_RX_CTRL = USBFS_UEP_R_RES_NAK;
    tx_busy = false;
    tx_zlp = false;
    tx.tail = tx.head;                  /* 旧会话没发完的内容不带进新会话 */
    rx_resume();
}

static void halts_apply(void) {
    uint8_t changed = core.halt_changed;
    core.halt_changed = 0;
    if (changed & 1) USBFSD->UEP1_TX_CTRL = core.halted & 1 ? USBFS_UEP_T_RES_STALL : USBFS_UEP_T_RES_NAK;
    if (changed & 2) {
        USBFSD->UEP2_RX_CTRL = core.halted & 2 ? USBFS_UEP_R_RES_STALL : USBFS_UEP_R_RES_NAK;
        rx_resume();
    }
    if (changed & 4) {
        USBFSD->UEP3_TX_CTRL = core.halted & 4 ? USBFS_UEP_T_RES_STALL : USBFS_UEP_T_RES_NAK;
        tx_busy = false;
        tx_pump();
    }
}

static void ep0_load(void) {
    uint16_t n = core.reply_len < sizeof ep0 ? core.reply_len : (uint16_t)sizeof ep0;
    if (n) memcpy(ep0, core.reply, n);
    core.reply += n;
    core.reply_len = (uint16_t)(core.reply_len - n);
    USBFSD->UEP0_TX_LEN = n;
}

static void on_setup(void) {
    uint8_t s[8];
    memcpy(s, ep0, 8);
    ep0_out = false;
    switch (usb_core_setup(&core, s)) {
    case USB_DATA_IN:
        ep0_load();
        USBFSD->UEP0_TX_CTRL = USBFS_UEP_T_TOG | USBFS_UEP_T_RES_ACK;
        USBFSD->UEP0_RX_CTRL = USBFS_UEP_R_TOG | USBFS_UEP_R_RES_ACK;
        break;
    case USB_STATUS_IN:
        USBFSD->UEP0_TX_LEN = 0;
        USBFSD->UEP0_TX_CTRL = USBFS_UEP_T_TOG | USBFS_UEP_T_RES_ACK;
        USBFSD->UEP0_RX_CTRL = USBFS_UEP_R_TOG | USBFS_UEP_R_RES_NAK;
        break;
    case USB_DATA_OUT:
        ep0_out = true;
        USBFSD->UEP0_TX_CTRL = USBFS_UEP_T_TOG | USBFS_UEP_T_RES_NAK;
        USBFSD->UEP0_RX_CTRL = USBFS_UEP_R_TOG | USBFS_UEP_R_RES_ACK;
        break;
    case USB_STALL:
        USBFSD->UEP0_TX_CTRL = USBFS_UEP_T_TOG | USBFS_UEP_T_RES_STALL;
        USBFSD->UEP0_RX_CTRL = USBFS_UEP_R_TOG | USBFS_UEP_R_RES_STALL;
        break;
    }
    if (core.reset_endpoints) endpoints_reset();
    if (core.halt_changed) halts_apply();
}

static void on_ep0_in(void) {
    if (core.address_pending) {
        core.address_pending = false;
        USBFSD->DEV_ADDR = (uint8_t)((USBFSD->DEV_ADDR & USBFS_UDA_GP_BIT) | core.address);
    }
    if (core.reply_len || core.reply_zlp) {
        if (!core.reply_len) core.reply_zlp = false;
        ep0_load();
        USBFSD->UEP0_TX_CTRL ^= USBFS_UEP_T_TOG;    /* 应答保持 ACK */
    } else {
        set_tx(&USBFSD->UEP0_TX_CTRL, USBFS_UEP_T_RES_NAK);
    }
}

static void on_ep0_out(bool toggle_ok) {
    if (!ep0_out || !toggle_ok) return;             /* 其余是读请求的状态阶段 */
    ep0_out = false;
    bool ok = usb_core_data_out(&core, ep0, USBFSD->RX_LEN);
    USBFSD->UEP0_TX_LEN = 0;
    USBFSD->UEP0_TX_CTRL = (uint8_t)(USBFS_UEP_T_TOG | (ok ? USBFS_UEP_T_RES_ACK : USBFS_UEP_T_RES_STALL));
}

static void on_transfer(uint8_t st) {
    uint8_t ep = st & USBFS_UIS_ENDP_MASK;
    bool toggle_ok = st & USBFS_UIS_TOG_OK;
    switch (st & USBFS_UIS_TOKEN_MASK) {
    case USBFS_UIS_TOKEN_SETUP:
        on_setup();
        break;
    case USBFS_UIS_TOKEN_IN:
        if (ep == 0) on_ep0_in();
        if (ep == 3) {
            USBFSD->UEP3_TX_CTRL ^= USBFS_UEP_T_TOG;
            set_tx(&USBFSD->UEP3_TX_CTRL, USBFS_UEP_T_RES_NAK);
            tx_busy = false;
            tx_pump();
        }
        break;
    case USBFS_UIS_TOKEN_OUT:
        if (ep == 0) on_ep0_out(toggle_ok);
        if (ep == 2 && toggle_ok) {
            USBFSD->UEP2_RX_CTRL ^= USBFS_UEP_R_TOG;
            (void)ring_put(&rx, ep2, USBFSD->RX_LEN);   /* 只在放得下时才 ACK */
            rx_resume();
        }
        break;
    default:
        break;
    }
}

void __attribute__((interrupt)) bsp_usbfs(void) {
    uint8_t flag = USBFSD->INT_FG, st = USBFSD->INT_ST;
    if (flag & USBFS_UIF_TRANSFER) {
        on_transfer(st);                /* INT_BUSY 已置位：清标志前自动回 NAK */
        USBFSD->INT_FG = USBFS_UIF_TRANSFER;
    } else if (flag & USBFS_UIF_BUS_RST) {
        usb_core_reset(&core);
        ep0_out = false;
        suspended = false;
        USBFSD->DEV_ADDR = 0;
        USBFSD->UEP0_RX_CTRL = USBFS_UEP_R_RES_ACK;
        USBFSD->UEP0_TX_CTRL = USBFS_UEP_T_RES_NAK;
        endpoints_reset();
        USBFSD->INT_FG = USBFS_UIF_BUS_RST;
    } else if (flag & USBFS_UIF_SUSPEND) {
        USBFSD->INT_FG = USBFS_UIF_SUSPEND;
        suspended = USBFSD->MIS_ST & USBFS_UMS_SUSPEND;
    } else {
        USBFSD->INT_FG = flag;
    }
}

bool bsp_usb_start(void) {
    static const char hex[] = "0123456789ABCDEF";
    if (bsp_clock() == BSP_CLK_HSI_RAW) return false;
    if (started) return true;
    /* 序列号取自芯片唯一标识（RM 表 31-1），主机据此给出固定的串口名。 */
    const volatile uint32_t *uid = CHIP_UID;
    uint32_t id = uid[0] ^ uid[1] ^ uid[2];
    memcpy(core.serial, "KCD", 3);
    for (int i = 0; i < 8; i++) core.serial[3 + i] = hex[id >> (28 - 4 * i) & 15];
    core.serial[11] = 0;

    RCC->AHBPCENR |= RCC_OTGFSEN;
    (void)RCC->AHBPCENR;
    USBFSD->BASE_CTRL = USBFS_UC_RESET_SIE | USBFS_UC_CLR_ALL;
    bsp_delay_ms(1);
    USBFSD->BASE_CTRL = 0;
    USBFSD->INT_EN = USBFS_UIE_SUSPEND | USBFS_UIE_BUS_RST | USBFS_UIE_TRANSFER;
    USBFSD->UEP4_1_MOD = USBFS_UEP1_TX_EN;
    USBFSD->UEP2_3_MOD = USBFS_UEP2_RX_EN | USBFS_UEP3_TX_EN;
    USBFSD->UEP0_DMA = (uint32_t)ep0;
    USBFSD->UEP1_DMA = (uint32_t)ep1;
    USBFSD->UEP2_DMA = (uint32_t)ep2;
    USBFSD->UEP3_DMA = (uint32_t)ep3;
    USBFSD->UEP1_TX_LEN = 0;
    USBFSD->UEP3_TX_LEN = 0;
    USBFSD->UEP0_RX_CTRL = USBFS_UEP_R_RES_ACK;
    USBFSD->UEP0_TX_CTRL = USBFS_UEP_T_RES_NAK;
    usb_core_reset(&core);
    endpoints_reset();
    /* 内部 1.5k 上拉（RM 表 23-2），板上没有外部上拉。 */
    USBFSD->UDEV_CTRL = USBFS_UD_PD_DIS | USBFS_UD_PORT_EN;
    USBFSD->BASE_CTRL = USBFS_UC_DEV_PU_EN | USBFS_UC_INT_BUSY | USBFS_UC_DMA_EN;
    started = true;
    bsp_irq_enable(USBFS_IRQn);
    return true;
}

bool bsp_usb_configured(void) { return started && core.config; }
bool bsp_usb_open(void) { return bsp_usb_configured() && !suspended && core.dtr; }

bool bsp_usb_suspended(void) { return suspended; }

void bsp_usb_flush_tx(void) {
    bsp_irq_disable(USBFS_IRQn);
    tx.tail = tx.head;
    tx_zlp = false;
    if (started) bsp_irq_enable(USBFS_IRQn);
}

size_t bsp_usb_write(const void *data, size_t n) {
    bool ok;
    if (!bsp_usb_open()) return 0;
    bsp_irq_disable(USBFS_IRQn);
    ok = ring_put(&tx, data, (uint32_t)n);
    tx_pump();
    bsp_irq_enable(USBFS_IRQn);
    return ok ? n : 0;
}

size_t bsp_usb_read(void *data, size_t cap) {
    size_t n = ring_get(&rx, data, (uint32_t)cap);
    if (n && rx_paused) {
        bsp_irq_disable(USBFS_IRQn);
        rx_resume();
        bsp_irq_enable(USBFS_IRQn);
    }
    return n;
}
