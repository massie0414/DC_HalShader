#include <kos.h>
#include "domain_shader.h"
#include "hull_shader.h"
#include "render.h"
#include "terrain.h"
#include "texture.h"

#define NEAR_DEPTH 3.0f
#define FOG_END 2600.0f
#define MAX_TRIANGLES 10000     /* 頂点バッファと処理時間に収めるための上限 */

static const vec3_t fog_color = {0.70f, 0.80f, 0.88f};
static const vec3_t sky_color = {0.24f, 0.46f, 0.78f};
static const uint32_t sea_argb = 0xff0a2b56; /* texture.c の deep と同じ色 */

static textures_t textures;
static pvr_poly_hdr_t color_header, light_header, wire_header, flat_header, sea_header;

/* ハルシェーダーの出力。カリングで残ったパッチだけを並べる */
static struct { const patch_t *patch; patch_constants_t constants; } visible[PATCH_COUNT];
static int visible_count;

/* ---- 準備 ------------------------------------------------------------- */

static void compile_header(pvr_poly_hdr_t *header, pvr_list_t list, pvr_ptr_t texture, int size, uint32_t format,
                           pvr_cull_mode_t culling, bool fog) {
    pvr_poly_cxt_t context;
    if (texture) {
        pvr_poly_cxt_txr(&context, list, format | PVR_TXRFMT_TWIDDLED, size, size, texture, PVR_FILTER_BILINEAR);
        context.txr.mipmap = PVR_MIPMAP_ENABLE;
        context.txr.uv_clamp = PVR_UVCLAMP_UV;
    } else {
        pvr_poly_cxt_col(&context, list);
    }
    context.gen.culling = culling;
    context.gen.fog_type = fog ? PVR_FOG_TABLE : PVR_FOG_DISABLE;
    pvr_poly_compile(header, &context);
}

static void init_fog(void) {
    /* PVR のフォグ表は 1/w で引く。i 番目が表す奥行きを逆算して濃さを入れる */
    float table[129];
    for (int i = 0; i <= 128; ++i) {
        const float depth = FOG_END / ((float)(1 << (i >> 4)) * (float)((i & 15) + 16) / 16.0f);
        const float t = depth / FOG_END;
        table[i] = clampf(1.02f - 1.02f * expf(-4.0f * t * t * t), 0.0f, 1.0f);
    }
    pvr_fog_table_color(1.0f, fog_color.x, fog_color.y, fog_color.z);
    pvr_fog_far_depth(FOG_END);
    pvr_fog_table_custom(table);
}

bool render_init(void) {
    if (!textures_upload(&textures))
        return false;
    init_fog();
    pvr_set_bg_color(fog_color.x, fog_color.y, fog_color.z);
    /* テッセレーターが作る三角形は、上から見て時計回り */
    compile_header(&color_header, PVR_LIST_OP_POLY, textures.color, COLOR_TEXTURE_SIZE, PVR_TXRFMT_RGB565,
                   PVR_CULLING_CCW, true);
    compile_header(&light_header, PVR_LIST_OP_POLY, textures.light, LIGHT_TEXTURE_SIZE, PVR_TXRFMT_RGB565,
                   PVR_CULLING_CCW, true);
    compile_header(&wire_header, PVR_LIST_TR_POLY, textures.wire, WIRE_TEXTURE_SIZE, PVR_TXRFMT_ARGB4444,
                   PVR_CULLING_CCW, true);
    compile_header(&flat_header, PVR_LIST_OP_POLY, NULL, 0, 0, PVR_CULLING_NONE, false);
    compile_header(&sea_header, PVR_LIST_OP_POLY, NULL, 0, 0, PVR_CULLING_NONE, true);
    return true;
}

/* ---- カメラ ------------------------------------------------------------ */

basis_t camera_basis(const camera_t *c) {
    const float sy = sinf(c->yaw), cy = cosf(c->yaw), sp = sinf(c->pitch), cp = cosf(c->pitch);
    return (basis_t){{cy, 0, -sy}, {-sy * sp, cp, -cy * sp}, {sy * cp, sp, cy * cp}};
}

/* ワールド座標から「画面の座標 x 奥行き」(w = 奥行き) への行列を SH-4 に読み込む */
static void load_matrix(const camera_t *camera) {
    const basis_t b = camera_basis(camera);
    const vec3_t x = v_mad(v_mul(b.right, FOCAL), b.forward, SCREEN_W * 0.5f);
    const vec3_t y = v_mad(v_mul(b.up, -FOCAL), b.forward, SCREEN_H * 0.5f);
    const vec3_t w = b.forward, p = camera->position;
    const matrix_t m __attribute__((aligned(32))) = {
        {x.x, y.x, 0, w.x},
        {x.y, y.y, 0, w.y},
        {x.z, y.z, 0, w.z},
        {-v_dot(x, p), -v_dot(y, p), 0, -v_dot(w, p)},
    };
    mat_load(&m);
}

static void set_frustum(frame_constants_t *cb, const camera_t *camera) {
    const basis_t b = camera_basis(camera);
    const float tx = SCREEN_W * 0.5f / FOCAL, ty = SCREEN_H * 0.5f / FOCAL;
    const vec3_t normals[FRUSTUM_PLANES] = {
        v_mad(b.right, b.forward, tx), v_mad(v_mul(b.right, -1), b.forward, tx),
        v_mad(b.up, b.forward, ty), v_mad(v_mul(b.up, -1), b.forward, ty), b.forward,
    };
    for (int i = 0; i < FRUSTUM_PLANES; ++i)
        cb->frustum[i] = (plane_t){normals[i], -v_dot(normals[i], camera->position)};
    cb->frustum[4].d -= NEAR_DEPTH;
}

/* ---- ハルシェーダーのステージ --------------------------------------------- */

static int run_hull_shader(const frame_constants_t *cb, partitioning_t mode) {
    int triangles = 0;
    visible_count = 0;
    for (int i = 0; i < PATCH_COUNT; ++i) {
        patch_constants_t *out = &visible[visible_count].constants;
        hs_patch_constant(cb, &terrain_patches[i], out);
        if (out->edges[0] <= 0.0f)
            continue; /* 分割数 0 のパッチは捨てる */
        visible[visible_count++].patch = &terrain_patches[i];
        triangles += tess_count_triangles(out, mode);
    }
    return triangles;
}

void render_hull_stage(const scene_t *scene, render_stats_t *stats) {
    const uint64_t start = timer_us_gettime64();
    frame_constants_t cb = {
        .lod_camera = scene->lod_camera.position,
        .proj_scale = FOCAL,
        .adaptive = scene->adaptive,
        .uniform_factor = scene->uniform_factor,
        .target_pixels = scene->target_pixels,
        .factor_scale = 1.0f,
        .max_factor = tess_max_factor(scene->partitioning),
        .cull = scene->cull,
    };
    set_frustum(&cb, &scene->lod_camera);

    /* 多すぎるときは、全部のパッチの分割数を同じ割合で下げてやり直す。割合が共通なので、すき間はできない */
    int triangles = run_hull_shader(&cb, scene->partitioning);
    for (int i = 0; i < 12 && triangles > MAX_TRIANGLES; ++i) {
        cb.factor_scale *= fminf(sqrtf((float)MAX_TRIANGLES / (float)triangles), 0.95f);
        triangles = run_hull_shader(&cb, scene->partitioning);
    }
    stats->limited = cb.factor_scale < 1.0f;
    stats->patches = visible_count;
    stats->ds_calls = stats->triangles = 0;
    stats->ds_ms = 0.0f;
    stats->hs_ms = (float)(timer_us_gettime64() - start) * 1e-3f;
}

/* ---- テッセレーター + ドメインシェーダーのステージ --------------------------- */

/* 線は半透明リストで描く。頂点の計算が 1 回で済むよう、面を送るときに一緒に作ってためておく */
#define MAX_WIRE_VERTICES (MAX_TRIANGLES * 2)
static pvr_vertex_t wire_vertices[MAX_WIRE_VERTICES] __attribute__((aligned(32)));
static int wire_count;
static const float corner_uv[3][2] = {{0, 0}, {1, 0}, {0, 1}};

/* 面と線の色。0 なら作らない */
typedef struct { uint32_t face, wire; } colors_t;

static inline void write_vertex(pvr_vertex_t *out, bool end, float x, float y, float z, float u, float v, uint32_t argb) {
    out->flags = end ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
    out->x = x;
    out->y = y;
    out->z = z;
    out->u = u;
    out->v = v;
    out->argb = argb;
    out->oargb = 0;
}

static inline void send_vertex(bool end, float x, float y, float z, float u, float v, uint32_t argb) {
    pvr_vertex_t *out = pvr_dr_target();
    write_vertex(out, end, x, y, z, u, v, argb);
    pvr_dr_commit(out);
}

static void send_strips(const tess_output_t *tess, const domain_output_t *points, colors_t colors) {
    if (colors.face) {
        for (int i = 0; i < tess->strip_count; ++i) {
            const strip_vertex_t s = tess->strip[i];
            const domain_output_t *p = &points[s.point];
            send_vertex(s.end, p->x, p->y, p->z, p->u, p->v, colors.face);
        }
    }
    if (colors.wire && wire_count + tess->strip_count <= MAX_WIRE_VERTICES) {
        for (int i = 0; i < tess->strip_count; ++i) {
            const strip_vertex_t s = tess->strip[i];
            const domain_output_t *p = &points[s.point];
            write_vertex(&wire_vertices[wire_count++], s.end, p->x, p->y, p->z, corner_uv[s.corner][0],
                         corner_uv[s.corner][1], colors.wire);
        }
    }
}

typedef struct { vec3_t world; float depth, u, v, wire_u, wire_v; } clip_vertex_t;

/* PVR はカメラの後ろへ回り込む三角形を描けないので、手前の面で切ってから送る */
static void send_clipped(const camera_t *camera, const tess_output_t *tess, const domain_output_t *points,
                         const vec3_t *world, colors_t colors) {
    static const uint8_t order[2][4] = {{0, 1, 2, 0}, {0, 1, 3, 2}}; /* 多角形の順をストリップの順に直す */
    const vec3_t forward = camera_basis(camera).forward;
    int start = 0;
    for (int i = 0; i < tess->strip_count; ++i) {
        if (i - start >= 2) {
            const bool odd = (i - start) & 1; /* ストリップは 1 つおきに向きが逆になる */
            clip_vertex_t in[3], out[4];
            for (int k = 0; k < 3; ++k) {
                const strip_vertex_t s = tess->strip[odd && k < 2 ? i - 1 - k : i - 2 + k];
                in[k] = (clip_vertex_t){world[s.point], v_dot(v_sub(world[s.point], camera->position), forward),
                                        points[s.point].u, points[s.point].v, corner_uv[s.corner][0], corner_uv[s.corner][1]};
            }
            int count = 0;
            for (int k = 0; k < 3; ++k) {
                const clip_vertex_t *a = &in[k], *b = &in[(k + 1) % 3];
                if (a->depth >= NEAR_DEPTH)
                    out[count++] = *a;
                if ((a->depth >= NEAR_DEPTH) != (b->depth >= NEAR_DEPTH)) {
                    const float t = (NEAR_DEPTH - a->depth) / (b->depth - a->depth);
                    out[count++] = (clip_vertex_t){v_lerp(a->world, b->world, t), NEAR_DEPTH, lerpf(a->u, b->u, t),
                                                   lerpf(a->v, b->v, t), lerpf(a->wire_u, b->wire_u, t),
                                                   lerpf(a->wire_v, b->wire_v, t)};
                }
            }
            for (int k = 0; k < count; ++k) {
                const clip_vertex_t *c = &out[order[count == 4][k]];
                float x = c->world.x, y = c->world.y, z = c->world.z;
                mat_trans_single(x, y, z);
                if (colors.face)
                    send_vertex(k == count - 1, x, y, z, c->u, c->v, colors.face);
                if (colors.wire && wire_count + count - k <= MAX_WIRE_VERTICES)
                    write_vertex(&wire_vertices[wire_count++], k == count - 1, x, y, z, c->wire_u, c->wire_v, colors.wire);
            }
        }
        if (tess->strip[i].end)
            start = i + 1;
    }
}

/* 0..1 → 青 → 水色 → 緑 → 黄 → 赤 */
static uint32_t heat_color(float t) {
    return pack_argb(1, 1.5f - fabsf(4 * t - 3), 1.5f - fabsf(4 * t - 2), 1.5f - fabsf(4 * t - 1));
}

static colors_t patch_colors(const scene_t *scene, const patch_constants_t *constants) {
    uint32_t color = scene->display == DISPLAY_WIRE ? 0xff182434 : 0xffffffff;
    if (scene->heatmap) /* 分割数を対数で色に変える */
        color = heat_color(logf((constants->inside[0] + constants->inside[1]) * 0.5f) / logf(MAX_TESS_FACTOR));
    switch (scene->display) {
    case DISPLAY_SOLID:
        return (colors_t){color, 0};
    case DISPLAY_WIRE:
        return (colors_t){0, color};
    default:
        return (colors_t){color, 0xb0101820};
    }
}

/* パッチを囲む箱の、一番手前の奥行き */
static float nearest_depth(const patch_t *patch, const camera_t *camera, vec3_t forward) {
    const vec3_t *lo = &patch->points[0].world, *hi = &patch->points[3].world;
    const vec3_t p = {forward.x >= 0 ? lo->x : hi->x, forward.y >= 0 ? patch->min_y : patch->max_y,
                      forward.z >= 0 ? lo->z : hi->z};
    return v_dot(v_sub(p, camera->position), forward);
}

/* 残ったパッチを分割し、頂点を求めて送る */
static void draw_patches(const scene_t *scene, render_stats_t *stats) {
    static tess_output_t tess;
    static domain_output_t points[TESS_MAX_POINTS];
    static vec3_t world[TESS_MAX_POINTS];
    const uint64_t start = timer_us_gettime64();
    const vec3_t forward = camera_basis(&scene->camera).forward;

    load_matrix(&scene->camera);
    for (int i = 0; i < visible_count; ++i) {
        const patch_t *patch = visible[i].patch;
        const patch_constants_t *constants = &visible[i].constants;
        const bool clip = nearest_depth(patch, &scene->camera, forward) < NEAR_DEPTH;
        const colors_t colors = patch_colors(scene, constants);

        tessellate(constants, scene->partitioning, &tess);
        domain_shader(patch, &tess, points, clip ? world : NULL);
        if (clip)
            send_clipped(&scene->camera, &tess, points, world, colors);
        else
            send_strips(&tess, points, colors);
        stats->ds_calls += tess.point_count;
        stats->triangles += tess.triangle_count;
    }
    stats->ds_ms = (float)(timer_us_gettime64() - start) * 1e-3f;
}

/* ---- 背景 -------------------------------------------------------------- */

static void send_row(float y, float z, uint32_t argb, bool last) {
    send_vertex(false, 0, y, z, 0, 0, argb);
    send_vertex(last, SCREEN_W, y, z, 0, 0, argb);
}

/* 空と、地形の外側に広がる海 */
static void draw_background(const camera_t *camera) {
    const basis_t b = camera_basis(camera);
    const float horizon = SCREEN_H * 0.5f + FOCAL * tanf(camera->pitch);
    const uint32_t fog = pack_argb(1, fog_color.x, fog_color.y, fog_color.z);
    if (horizon > 0) {
        pvr_prim(&flat_header, sizeof(flat_header));
        send_row(horizon - 420, 1e-5f, pack_argb(1, sky_color.x, sky_color.y, sky_color.z), false);
        send_row(horizon, 1e-5f, fog, true);
    }
    pvr_prim(&sea_header, sizeof(sea_header));
    const float top = fmaxf(horizon + 1, 0);
    for (int i = 0; i <= 16 && top < SCREEN_H; ++i) {
        const float t = (float)i / 16, y = top + (SCREEN_H - top) * t * t;
        /* 画面の y 行目を通る視線が、海面に届くまでの奥行き */
        const float down = -(b.forward.y + b.up.y * (SCREEN_H * 0.5f - y) / FOCAL);
        const float depth = (camera->position.y - SEA_Y) / fmaxf(down, 1e-4f);
        send_row(y, 0.998f / depth, sea_argb, i == 16); /* 地形の海面よりわずかに奥 */
    }
}

void render_opaque(const scene_t *scene, render_stats_t *stats) {
    wire_count = 0;
    if (scene->display != DISPLAY_WIRE) {
        if (!scene->lod_frozen) /* 固定中は、捨てられたパッチが見えるように背景を描かない */
            draw_background(&scene->camera);
        pvr_prim(scene->heatmap ? &light_header : &color_header, sizeof(pvr_poly_hdr_t));
    }
    draw_patches(scene, stats);
}

void render_wire(void) {
    if (wire_count == 0)
        return;
    pvr_prim(&wire_header, sizeof(wire_header));
    pvr_prim(wire_vertices, (size_t)wire_count * sizeof(wire_vertices[0]));
}
