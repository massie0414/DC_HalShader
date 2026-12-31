/* 高さマップと制御点。 */
#ifndef TERRAIN_H
#define TERRAIN_H

#include "pipeline.h"

#define TERRAIN_SEED 7         /* 変えると違う島になる */
#define TEXELS_PER_PATCH 16     /* 分割数が上限のとき、分割点と高さマップの点がちょうど重なる */
#define HEIGHT_CELLS (GRID_SIZE * TEXELS_PER_PATCH)
#define HEIGHT_SIZE (HEIGHT_CELLS + 1)
#define HEIGHT_SCALE 300.0f     /* 高さマップの値 1.0 に対応する高さ */
#define SEA_LEVEL 0.16f
#define SEA_Y (SEA_LEVEL * HEIGHT_SCALE)

extern float height_map[HEIGHT_SIZE][HEIGHT_SIZE]; /* [z][x]。0..1、海底も含む */
extern patch_t terrain_patches[PATCH_COUNT];

/* 高さマップをノイズで作り、制御点を用意する。progress には 0..1 を渡す */
void terrain_build(void (*progress)(float));

/* グリッド座標から地表の高さを求める。海面より低い所は海面にそろえる */
static inline float terrain_height(float gx, float gz) {
    const float x = gx * TEXELS_PER_PATCH, z = gz * TEXELS_PER_PATCH;
    int ix = (int)x, iz = (int)z;
    if (ix > HEIGHT_CELLS - 1)
        ix = HEIGHT_CELLS - 1;
    if (iz > HEIGHT_CELLS - 1)
        iz = HEIGHT_CELLS - 1;
    const float fx = x - (float)ix, fz = z - (float)iz;
    const float *a = &height_map[iz][ix], *b = a + HEIGHT_SIZE;
    const float h0 = a[0] + (a[1] - a[0]) * fx, h1 = b[0] + (b[1] - b[0]) * fx;
    return fmaxf(h0 + (h1 - h0) * fz, SEA_LEVEL) * HEIGHT_SCALE;
}

/* ワールド座標から求める。地形の外は海面 */
static inline float terrain_height_at(float x, float z) {
    const float gx = x / PATCH_SIZE + GRID_SIZE * 0.5f, gz = z / PATCH_SIZE + GRID_SIZE * 0.5f;
    if (gx < 0 || gz < 0 || gx > GRID_SIZE || gz > GRID_SIZE)
        return SEA_Y;
    return terrain_height(gx, gz);
}

#endif
