/* 起動時に作るテクスチャ。DX12 版のピクセルシェーダー (TerrainPS.hlsl) の仕事をここで済ませておく。 */
#ifndef TEXTURE_H
#define TEXTURE_H

#include <dc/pvr.h>
#include <stdbool.h>

#define COLOR_TEXTURE_SIZE 1024
#define LIGHT_TEXTURE_SIZE 256
#define WIRE_TEXTURE_SIZE 64

typedef struct {
    pvr_ptr_t color;            /* 地形の色 x 光。RGB565 */
    pvr_ptr_t light;            /* 光だけ (ヒートマップ用)。RGB565 */
    pvr_ptr_t wire;             /* 三角形の輪郭線。ARGB4444 */
} textures_t;

/* 高さマップから地形の絵を計算する (メインメモリに置く)。progress には 0..1 を渡す */
bool textures_bake(void (*progress)(float));
/* VRAM へ送る。pvr_init の後に呼ぶ */
bool textures_upload(textures_t *textures);

#endif
