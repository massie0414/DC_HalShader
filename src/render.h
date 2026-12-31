/* パイプライン全体を動かして PVR へ送る。 */
#ifndef RENDER_H
#define RENDER_H

#include "pipeline.h"

#define SCREEN_W 640
#define SCREEN_H 480
#define FOCAL 514.7f            /* (画面の高さ / 2) / tan(垂直画角 50 度 / 2)。DX12 版の g_ProjScale */

typedef struct { vec3_t position; float yaw, pitch; } camera_t; /* yaw = 0 で +Z を向く。pitch は上が正 */
typedef struct { vec3_t right, up, forward; } basis_t;

typedef enum { DISPLAY_SOLID, DISPLAY_SOLID_WIRE, DISPLAY_WIRE, DISPLAY_COUNT } display_t;

typedef struct {
    camera_t camera;            /* 描画用カメラ */
    camera_t lod_camera;        /* カリングと分割数の計算に使うカメラ */
    bool lod_frozen;
    display_t display;
    bool heatmap;
    partitioning_t partitioning;
    bool adaptive, cull;
    float uniform_factor, target_pixels;
} scene_t;

typedef struct {
    int patches;                /* カリングで残ったパッチ */
    int ds_calls;               /* ドメインシェーダーを呼んだ回数 */
    int triangles;
    bool limited;               /* 三角形が多すぎて、全体を粗くした */
    float hs_ms, ds_ms;         /* ハルシェーダー / テッセレーター以降にかかった時間 */
} render_stats_t;

basis_t camera_basis(const camera_t *camera);

bool render_init(void);
/* ハルシェーダーを実行する。pvr_scene_begin より前に呼ぶ */
void render_hull_stage(const scene_t *scene, render_stats_t *stats);
/* テッセレーターとドメインシェーダーを実行し、面を送る。不透明リストの中で呼ぶ */
void render_opaque(const scene_t *scene, render_stats_t *stats);
/* render_opaque が一緒に作った線を送る。半透明リストの中で呼ぶ */
void render_wire(void);

#endif
