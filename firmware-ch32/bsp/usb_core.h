/* USB CDC-ACM 的描述符与端点 0 请求处理，不碰寄存器，主机可测。 */
#ifndef KCD_USB_CORE_H
#define KCD_USB_CORE_H
#include <stdbool.h>
#include <stdint.h>

enum { USB_EP0_SIZE = 64, USB_BULK_SIZE = 64 };
typedef enum {
    USB_STALL,     /* 不支持 */
    USB_DATA_IN,   /* 发 reply，可能分多包 */
    USB_DATA_OUT,  /* 等主机发数据，再调 usb_core_data_out */
    USB_STATUS_IN  /* 无数据，回零长度包 */
} usb_action_t;

typedef struct {
    uint8_t address;          /* 状态阶段完成后才生效 */
    bool address_pending;
    uint8_t config;
    bool reset_endpoints;     /* 驱动应把数据端点恢复到 DATA0，处理后清零 */
    bool dtr;
    uint8_t halted;           /* bit0 = EP1 IN，bit1 = EP2 OUT，bit2 = EP3 IN */
    uint8_t halt_changed;     /* 位定义同上，驱动处理后清零 */
    uint8_t line_coding[7];
    uint8_t scratch[64];
    const uint8_t *reply;
    uint16_t reply_len;
    bool reply_zlp;           /* 长度是 64 的整数倍且短于主机请求，需补零长度包 */
    char serial[17];
} usb_core_t;

void usb_core_reset(usb_core_t *u);   /* 总线复位，保留序列号与串口参数 */
usb_action_t usb_core_setup(usb_core_t *u, const uint8_t setup[8]);
bool usb_core_data_out(usb_core_t *u, const uint8_t *data, uint16_t n);
#endif
