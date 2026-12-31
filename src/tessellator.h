/* テッセレーター。GPU では固定機能のステージ。 */
#ifndef TESSELLATOR_H
#define TESSELLATOR_H

#include <stdint.h>
#include "pipeline.h"

#define TESS_MAX_POINTS ((MAX_TESS_FACTOR + 1) * (MAX_TESS_FACTOR + 1))
#define TESS_MAX_STRIP 1024

typedef struct {
    uint16_t point;             /* 分割点の番号 */
    uint8_t corner;             /* 0..2。どの三角形でも 3 頂点の値がすべて違う (ワイヤーフレーム用) */
    uint8_t end;                /* ストリップの最後の頂点か */
} strip_vertex_t;

typedef struct {
    int point_count, strip_count, triangle_count;
    struct { float u, v; } points[TESS_MAX_POINTS]; /* SV_DomainLocation */
    strip_vertex_t strip[TESS_MAX_STRIP];
} tess_output_t;

/* モードごとの分割数の上限。fractional_odd は奇数にしかならないので 1 小さい (D3D12 の 64 と 63 と同じ関係) */
float tess_max_factor(partitioning_t mode);
/* 分割したときの三角形の数だけを求める */
int tess_count_triangles(const patch_constants_t *constants, partitioning_t mode);
void tessellate(const patch_constants_t *constants, partitioning_t mode, tess_output_t *output);

#endif
