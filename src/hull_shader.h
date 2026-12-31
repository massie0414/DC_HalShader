#ifndef HULL_SHADER_H
#define HULL_SHADER_H

#include "pipeline.h"

/* 制御点関数。出力する制御点ごとに呼ぶ */
const control_point_t *hs_main(const patch_t *patch, int control_point_id);
/* パッチ定数関数。パッチごとに 1 回呼び、分割数を決める。
 * 分割数がすべて 0 なら、そのパッチは捨てる */
void hs_patch_constant(const frame_constants_t *cb, const patch_t *patch, patch_constants_t *output);

#endif
