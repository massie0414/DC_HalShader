#ifndef DOMAIN_SHADER_H
#define DOMAIN_SHADER_H

#include "tessellator.h"

typedef struct {
    float x, y, z;              /* 画面の座標と 1/奥行き。カメラの後ろなら z < 0 */
    float u, v;                 /* 地形テクスチャの座標 */
} domain_output_t;

/* 分割点をまとめて変換する。先に、ワールド座標から画面の座標への行列を mat_load しておくこと。
 * world が NULL でなければ、ワールド座標も書き出す (手前でのクリップに使う) */
void domain_shader(const patch_t *patch, const tess_output_t *tess, domain_output_t *output, vec3_t *world);

#endif
