/* テッセレーションの各ステージで受け渡すデータ (DX12 版の Common.hlsli に相当)。
 *
 *   頂点シェーダー       terrain.c        制御点を作る (地形は動かないので、起動時に 1 回だけ)
 *   ハルシェーダー       hull_shader.c    パッチごとの分割数を決める
 *   テッセレーター       tessellator.c    パッチを分割して (u, v) と三角形のつなぎ方を作る
 *   ドメインシェーダー   domain_shader.c  (u, v) から頂点の位置を求める
 *
 * PowerVR2 にこれらのステージはないので、全部を SH-4 で計算する。
 *
 * 座標系: +X が右、+Y が上、+Z が奥。u = +X 方向、v = +Z 方向。 */
#ifndef PIPELINE_H
#define PIPELINE_H

#include <stdbool.h>
#include "vec.h"

#define GRID_SIZE 32            /* 1 辺あたりのパッチ数 */
#define PATCH_COUNT (GRID_SIZE * GRID_SIZE)
#define PATCH_SIZE 64.0f        /* パッチ 1 枚の大きさ */
#define WORLD_SIZE (GRID_SIZE * PATCH_SIZE)
#define MAX_TESS_FACTOR 16      /* 分割数の上限 (D3D12 では 64) */

/* 分割モード ([partitioning] 属性) */
typedef enum { PART_INTEGER, PART_FRACTIONAL_EVEN, PART_FRACTIONAL_ODD, PART_POW2, PART_COUNT } partitioning_t;

/* 制御点 (VS → HS → DS) */
typedef struct {
    vec3_t world;               /* ワールド座標 (高さ込み)。HS で分割数を決めるのに使う */
    float grid_x, grid_z;       /* グリッド座標 (整数値)。DS で位置を正確に求めるのに使う */
} control_point_t;

/* 入力パッチ。制御点の並び:
 *
 *     v
 *     ^   [2] ------ [3]
 *     |    |          |
 *     |   [0] ------ [1]
 *     +--------------------> u */
typedef struct {
    control_point_t points[4];
    float min_y, max_y;         /* パッチの中の高さの範囲 (カリング用) */
} patch_t;

/* パッチ定数 (HS → テッセレーター / DS) */
typedef struct {
    float edges[4];             /* SV_TessFactor       [0]: u=0, [1]: v=0, [2]: u=1, [3]: v=1 の辺 */
    float inside[2];            /* SV_InsideTessFactor [0]: u 方向, [1]: v 方向 */
} patch_constants_t;

typedef struct { vec3_t n; float d; } plane_t; /* 内側が正 */
#define FRUSTUM_PLANES 5        /* 左右上下と手前。奥はフォグで隠れるので判定しない */

/* 定数バッファ */
typedef struct {
    vec3_t lod_camera;          /* LOD 計算用カメラの位置 (固定できる) */
    plane_t frustum[FRUSTUM_PLANES]; /* 同じカメラの視錐台 */
    float proj_scale;           /* 距離 1 にある長さ 1 の物体が画面上で何ピクセルになるか */
    bool adaptive;              /* false: 一様, true: 適応型 */
    float uniform_factor;       /* 一様モードの分割数 */
    float target_pixels;        /* 適応型モードで目標にする辺の長さ (ピクセル) */
    float factor_scale;         /* ふだんは 1。三角形が多すぎるときに全体を粗くする */
    float max_factor;           /* 分割数の上限 */
    bool cull;                  /* 視錐台カリング */
} frame_constants_t;

#endif
