/* SDI 打印。寄存器与分包格式取自沁恒 EVT SRC/Debug/debug.c：
 * DATA0 最低字节为长度（最多 7），LinkE 取走后把 DATA0 清零。
 * EVT 版本死等 DATA0 归零，没有 LinkE 时会卡住；这里只查询一次就走。 */
#include "bsp_private.h"
#include "logic.h"

#define SDI_DATA0 (*(volatile uint32_t *)0xe0000380u)
#define SDI_DATA1 (*(volatile uint32_t *)0xe0000384u)

static uint8_t mem[2048];
static ring_t ring = { mem, sizeof mem, 0, 0 };
static bool started;

void bsp_sdi_write(const char *s, size_t n) { (void)ring_put(&ring, s, n); }

void bsp_sdi_poll(void) {
    uint8_t b[8] = { 0 };
    if (!started) {
        SDI_DATA0 = 0;
        started = true;
        return;
    }
    if (!ring_used(&ring) || SDI_DATA0 != 0) return;
    b[0] = (uint8_t)ring_get(&ring, b + 1, 7);
    SDI_DATA1 = (uint32_t)b[4] | (uint32_t)b[5] << 8 | (uint32_t)b[6] << 16 | (uint32_t)b[7] << 24;
    SDI_DATA0 = (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}
