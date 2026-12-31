/* 步骤调度：每步限时，任何结果都继续往下走。 */
#ifndef KCD_RUNNER_H
#define KCD_RUNNER_H
#include <stdbool.h>
#include "report.h"

typedef struct {
    const char *name;
    uint32_t timeout_ms;
    step_status_t on_timeout;
    uint16_t timeout_detail;
    bool needs_display;
    void (*enter)(uint32_t now);
    /* 返回 ST_RUNNING 表示未完。不得阻塞。 */
    step_status_t (*poll)(uint32_t elapsed, uint16_t *detail);
} step_t;

typedef struct {
    const step_t *steps;
    report_t *report;
    void (*changed)(unsigned id);
    unsigned cur, end;
    uint32_t since;
} runner_t;

void runner_start(runner_t *r, unsigned first, unsigned last);
void runner_tick(runner_t *r, uint32_t now, bool display_ok);
bool runner_busy(const runner_t *r);
/* 只有“待确认”的步骤能被人改判。 */
bool runner_confirm(runner_t *r, unsigned id, bool ok);
/* 人工标记“未安装，跳过”。只对装配件步骤有效；正在跑的步骤会立即结束。 */
bool runner_skip(runner_t *r, unsigned id);
#endif
