/* ハルシェーダー。DX12 版の TerrainHS.hlsl に対応する。
 *
 * ハルシェーダーは 2 つの関数でできている。
 *   hs_main           : 制御点を加工して次へ渡す (ここではそのまま通す)
 *   hs_patch_constant : パッチをどれくらい細かく分割するかを決める。一番の役割 */
#include "hull_shader.h"

/* 辺 1 本の分割数を求める。
 *
 * 隣り合うパッチが共有する辺は、両方で「まったく同じ分割数」にしないと、すき間 (クラック) ができる。
 * そのため、辺の両端の点だけから計算する (パッチの中心などは使わない)。
 * インライン展開すると、-ffast-math で呼び出し場所ごとに計算の順番が変わりうるので、noinline にする。 */
static __attribute__((noinline)) float edge_tess_factor(const frame_constants_t *cb, const vec3_t *p0, const vec3_t *p1) {
    float factor = cb->uniform_factor;
    if (cb->adaptive) {
        /* 辺を直径とする球が画面上で何ピクセルになるかを見積もり、目標の長さで割る */
        const float diameter = v_len(v_sub(*p1, *p0));
        const float dist = fmaxf(v_len(v_sub(v_mid(*p0, *p1), cb->lod_camera)), 1.0f);
        const float pixels = diameter * cb->proj_scale / dist;
        factor = pixels / cb->target_pixels;
    }
    return clampf(factor * cb->factor_scale, 1.0f, cb->max_factor);
}

/* パッチを囲む箱が、視錐台の完全に外側にあるか */
static bool outside_frustum(const frame_constants_t *cb, const patch_t *patch) {
    const vec3_t *lo = &patch->points[0].world, *hi = &patch->points[3].world;
    for (int i = 0; i < FRUSTUM_PLANES; ++i) {
        const plane_t *plane = &cb->frustum[i];
        /* 箱の頂点のうち、平面の法線方向に一番進んだ点。それでも外側なら、箱全体が外側 */
        const vec3_t p = {
            plane->n.x >= 0.0f ? hi->x : lo->x,
            plane->n.y >= 0.0f ? patch->max_y : patch->min_y,
            plane->n.z >= 0.0f ? hi->z : lo->z,
        };
        if (v_dot(plane->n, p) + plane->d < 0.0f)
            return true;
    }
    return false;
}

void hs_patch_constant(const frame_constants_t *cb, const patch_t *patch, patch_constants_t *output) {
    /* 視錐台カリング: 分割数を 0 にしたパッチは、テッセレーター以降へ送られない */
    if (cb->cull && outside_frustum(cb, patch)) {
        *output = (patch_constants_t){{0, 0, 0, 0}, {0, 0}};
        return;
    }

    const control_point_t *p = patch->points;
    output->edges[0] = edge_tess_factor(cb, &p[0].world, &p[2].world); /* u = 0 の辺 */
    output->edges[1] = edge_tess_factor(cb, &p[0].world, &p[1].world); /* v = 0 の辺 */
    output->edges[2] = edge_tess_factor(cb, &p[1].world, &p[3].world); /* u = 1 の辺 */
    output->edges[3] = edge_tess_factor(cb, &p[2].world, &p[3].world); /* v = 1 の辺 */

    /* 内部の分割数は、同じ方向に並ぶ 2 辺の大きい方 */
    output->inside[0] = fmaxf(output->edges[1], output->edges[3]);
    output->inside[1] = fmaxf(output->edges[0], output->edges[2]);
}

const control_point_t *hs_main(const patch_t *patch, int control_point_id) {
    return &patch->points[control_point_id]; /* そのまま通す */
}
