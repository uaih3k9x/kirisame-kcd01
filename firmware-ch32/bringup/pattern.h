/* 屏测试图，按行生成，不需要整帧缓冲。 */
#ifndef KCD_PATTERN_H
#define KCD_PATTERN_H
#include <stdint.h>
enum { PAT_W = 284, PAT_H = 76 };
typedef enum { PAT_RED, PAT_GREEN, PAT_BLUE, PAT_WHITE, PAT_BLACK, PAT_FRAME, PAT_COUNT } pattern_t;
/* PAT_FRAME：最外圈 1 像素白框。四角色块：左上红、右上绿、左下蓝、右下白。
 * 中间一个 F，正着能读说明方向和镜像都对。 */
void pattern_row(pattern_t pat, unsigned y, uint16_t out[PAT_W]);
#endif
