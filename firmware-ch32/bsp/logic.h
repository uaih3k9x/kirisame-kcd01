/* 与硬件无关的板级逻辑，主机可测。 */
#ifndef KCD_BSP_LOGIC_H
#define KCD_BSP_LOGIC_H
#include "bsp.h"

/* 单生产者、单消费者字节环，size 为 2 的幂。 */
typedef struct {
    uint8_t *buf;
    uint32_t size;
    volatile uint32_t head, tail;
} ring_t;
uint32_t ring_used(const ring_t *r);
uint32_t ring_free(const ring_t *r);
bool ring_put(ring_t *r, const void *data, uint32_t n);  /* 整块放入或完全不放 */
uint32_t ring_get(ring_t *r, void *data, uint32_t cap);

/* 显示供电状态机：LOCKED 只进不出。 */
enum { DISP_RAMP_MS = 100 };
typedef struct {
    bsp_disp_t state;
    bsp_lock_t lock;
    uint32_t since;
} disp_fsm_t;
void disp_fsm_init(disp_fsm_t *d, bool died_in_ramp);
bool disp_fsm_request(disp_fsm_t *d, bool on, bool sag, uint32_t now);
void disp_fsm_tick(disp_fsm_t *d, bool sag, uint32_t now);

/* 异常计数：满 TRAP_LIMIT 次就停机。flags 为 RCC_RSTSCKR 复位标志，返回本次启动的计数。
 * 自动复位（异常、晶振失效、看门狗）保留计数；断电、复位键、LinkE 复位都重新计数。
 * 停机后若仍被看门狗复位，计数还在，启动时直接再次停机。 */
enum { TRAP_LIMIT = 3, TRAP_FORGIVE_MS = 10 * 60 * 1000 };
uint32_t traps_at_boot(uint32_t traps, bool auto_reset, uint32_t flags);
#endif
