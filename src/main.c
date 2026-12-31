/* Dreamcast / PowerVR2 ハルシェーダーのサンプル。
 *
 * 32 x 32 枚の四角形パッチから、カメラに近いほど細かい地形を毎フレーム作る。
 * ステージの分担は pipeline.h、ハルシェーダー本体は hull_shader.c を参照。 */
#include <kos.h>
#include <dc/biosfont.h>
#include <dc/fs_dcload.h>
#include <stdio.h>
#include <stdlib.h>
#include "hud.h"
#include "render.h"
#include "terrain.h"
#include "texture.h"

KOS_INIT_FLAGS(INIT_DEFAULT);

#define PI 3.14159265f

typedef struct {
    scene_t scene;
    bool auto_fly, show_help;
    float fly_angle;
    camera_t saved_camera;      /* LOD カメラを固定する前の状態 */
    bool saved_auto_fly;
    uint32_t buttons;
    bool start_used;            /* START を押しながら他のボタンを押した */
    float hud_wait;
} state_t;

/* ---- カメラ ------------------------------------------------------------ */

static float wrap_angle(float a) {
    while (a > PI)
        a -= 2 * PI;
    while (a < -PI)
        a += 2 * PI;
    return a;
}

/* 島の中心の周りを飛ぶ。snap なら、すぐにその位置へ移る */
static void auto_fly(state_t *s, float dt, bool snap) {
    s->fly_angle = wrap_angle(s->fly_angle + dt * 0.06f);
    const float c = cosf(s->fly_angle), n = sinf(s->fly_angle), radius = WORLD_SIZE * 0.3f;
    /* 少し先まで地面の高さを調べ、山にぶつからない高さを保つ */
    float ground = SEA_Y;
    for (int i = 0; i <= 6; ++i)
        ground = fmaxf(ground, terrain_height_at(c * radius - n * i * 40, n * radius + c * i * 40));
    const camera_t target = {
        {c * radius, ground + 90, n * radius},
        atan2f(-n, c) - 0.45f, /* 進む向きから、少し島の中心側 */
        -0.24f,
    };
    camera_t *camera = &s->scene.camera;
    const float k = snap ? 1.0f : 1.0f - expf(-dt * 1.5f);
    camera->position = v_lerp(camera->position, target.position, k);
    camera->yaw = wrap_angle(camera->yaw + wrap_angle(target.yaw - camera->yaw) * k);
    camera->pitch = lerpf(camera->pitch, target.pitch, k);
}

static void toggle_auto_fly(state_t *s) {
    s->auto_fly = !s->auto_fly;
    s->fly_angle = atan2f(s->scene.camera.position.z, s->scene.camera.position.x); /* いまの方角から再開する */
}

/* LOD カメラを固定し、描画用カメラだけを後ろの上空へ移す。もう一度呼ぶと元に戻す */
static void toggle_freeze(state_t *s) {
    scene_t *scene = &s->scene;
    scene->lod_frozen = !scene->lod_frozen;
    if (scene->lod_frozen) {
        s->saved_camera = scene->lod_camera = scene->camera;
        s->saved_auto_fly = s->auto_fly;
        s->auto_fly = false;
        const vec3_t ahead = {sinf(scene->camera.yaw), 0, cosf(scene->camera.yaw)};
        scene->camera.position = v_mad(scene->camera.position, ahead, -330);
        scene->camera.position.y = 720;
        scene->camera.pitch = -0.80f;
    } else {
        scene->camera = s->saved_camera;
        s->auto_fly = s->saved_auto_fly;
    }
}

/* ---- 入力 ------------------------------------------------------------- */

static bool handle_input(state_t *s, float dt) {
    maple_device_t *device = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
    const cont_state_t *pad = device ? (const cont_state_t *)maple_dev_status(device) : NULL;
    if (!pad)
        return true;
    scene_t *scene = &s->scene;
    const uint32_t held = pad->buttons, pressed = held & ~s->buttons, released = s->buttons & ~held;
    s->buttons = held;

    const uint32_t reset = CONT_START | CONT_A | CONT_B | CONT_X | CONT_Y;
    if ((held & reset) == reset)
        return false;

    /* START は、押しながら他のボタンで補助の操作、単独なら離したときに自動飛行の切り替え */
    if (pressed & CONT_START)
        s->start_used = false;
    if (held & CONT_START) {
        if (pressed & CONT_A)
            scene->cull = !scene->cull;
        if (pressed & CONT_B)
            s->show_help = !s->show_help;
        if (pressed & (CONT_A | CONT_B | CONT_X | CONT_Y))
            s->start_used = true;
    } else {
        if ((released & CONT_START) && !s->start_used)
            toggle_auto_fly(s);
        if (pressed & CONT_A)
            scene->display = (scene->display + 1) % DISPLAY_COUNT;
        if (pressed & CONT_B)
            scene->heatmap = !scene->heatmap;
        if (pressed & CONT_X)
            scene->adaptive = !scene->adaptive;
        if (pressed & CONT_Y)
            toggle_freeze(s);
    }

    if (pressed & CONT_DPAD_RIGHT)
        scene->partitioning = (scene->partitioning + 1) % PART_COUNT;
    if (pressed & CONT_DPAD_LEFT)
        scene->partitioning = (scene->partitioning + PART_COUNT - 1) % PART_COUNT;
    const float finer = (held & CONT_DPAD_UP ? dt : 0.0f) - (held & CONT_DPAD_DOWN ? dt : 0.0f);
    if (scene->adaptive) /* 目標の辺が短いほど細かい */
        scene->target_pixels = clampf(scene->target_pixels * expf(-finer), 12.0f, 120.0f);
    else
        scene->uniform_factor = clampf(scene->uniform_factor + finer * 4.0f, 1.0f, MAX_TESS_FACTOR);

    const float x = abs(pad->joyx) > 16 ? pad->joyx / 128.0f : 0.0f, y = abs(pad->joyy) > 16 ? pad->joyy / 128.0f : 0.0f;
    const float move = (float)(pad->rtrig - pad->ltrig) / 255.0f;
    camera_t *camera = &scene->camera;
    if (x != 0.0f || y != 0.0f || fabsf(move) > 0.1f) {
        s->auto_fly = false;
        camera->yaw = wrap_angle(camera->yaw + x * 1.3f * dt);
        camera->pitch = clampf(camera->pitch - y * 1.0f * dt, -1.4f, 0.7f);
        camera->position = v_mad(camera->position, camera_basis(camera).forward, move * 220.0f * dt);
    }
    return true;
}

static void update(state_t *s, float dt) {
    scene_t *scene = &s->scene;
    if (s->auto_fly)
        auto_fly(s, dt, false);
    vec3_t *p = &scene->camera.position;
    const float limit = WORLD_SIZE * 0.65f;
    p->x = clampf(p->x, -limit, limit);
    p->z = clampf(p->z, -limit, limit);
    p->y = clampf(p->y, terrain_height_at(p->x, p->z) + 12.0f, 1200.0f); /* 地面にめり込まない */
    if (!scene->lod_frozen)
        scene->lod_camera = scene->camera;
}

/* ---- 文字 ------------------------------------------------------------- */

enum { ROW_MODE, ROW_COUNTS, ROW_TIMES, ROW_HELP };
static const char *const help_lines[] = {
    "A:SOLID/WIRE  B:HEATMAP  X:ADAPTIVE/UNIFORM  Y:FREEZE LOD",
    "PAD U/D:FINER/COARSER  PAD L/R:PARTITIONING  START:AUTO FLY",
    "STICK:LOOK  R/L:FORWARD/BACK  START+A:CULLING  START+B:HELP",
};
#define HELP_LINES ((int)(sizeof(help_lines) / sizeof(help_lines[0])))

static void update_hud(state_t *s, const render_stats_t *stats, float dt) {
    static const char *const names[PART_COUNT] = {"integer", "fractional_even", "fractional_odd", "pow2"};
    const scene_t *scene = &s->scene;
    if (scene->adaptive)
        hud_set(ROW_MODE, "ADAPTIVE %.0fpx  %s  CULL %s%s%s", (double)scene->target_pixels, names[scene->partitioning],
                scene->cull ? "ON" : "OFF", scene->lod_frozen ? "  FROZEN" : "", stats->limited ? "  LIMITED" : "");
    else
        hud_set(ROW_MODE, "UNIFORM x%.1f  %s  CULL %s%s%s", (double)scene->uniform_factor, names[scene->partitioning],
                scene->cull ? "ON" : "OFF", scene->lod_frozen ? "  FROZEN" : "", stats->limited ? "  LIMITED" : "");

    s->hud_wait -= dt; /* 数字は読みやすいよう、1 秒に 4 回だけ変える */
    if (s->hud_wait > 0.0f)
        return;
    s->hud_wait = 0.25f;
    pvr_stats_t pvr;
    pvr_get_stats(&pvr);
    hud_set(ROW_COUNTS, "HS %d>%d PATCHES  DS %d  TRI %d", PATCH_COUNT, stats->patches, stats->ds_calls,
            stats->triangles);
    hud_set(ROW_TIMES, "%2d FPS  HS %.1fms  TESS+DS %.1fms", (int)(pvr.frame_rate + 0.5f), (double)stats->hs_ms,
            (double)stats->ds_ms);
}

static void draw_hud(const state_t *s) {
    hud_rects_begin();
    hud_rect(24, 24, 440, 56, 0, 0xa0101420);
    if (s->show_help)
        hud_rect(24, 400, 592, 56, 0, 0xa0101420);
    hud_text_begin();
    hud_text(ROW_MODE, 32, 28, 0xffffd860);
    hud_text(ROW_COUNTS, 32, 44, 0xffffffff);
    hud_text(ROW_TIMES, 32, 60, 0xffffffff);
    for (int i = 0; i < HELP_LINES && s->show_help; ++i)
        hud_text(ROW_HELP + i, 32, 404 + i * 16, 0xffd8e0ec);
}

/* 準備中は、まだ PVR を使わずに画面へ直接描く */
static void show_progress(float t) {
    bfont_draw_str(vram_s + 200 * SCREEN_W + 200, SCREEN_W, true, "GENERATING TERRAIN");
    for (int y = 240; y < 248; ++y)
        for (int x = 0; x < 240; ++x)
            vram_s[y * SCREEN_W + 200 + x] = x < t * 240 ? 0xffff : 0x4208;
}
static void terrain_progress(float t) { show_progress(t * 0.5f); }
static void texture_progress(float t) { show_progress(0.5f + t * 0.5f); }

/* ---- メインループ ------------------------------------------------------ */

int main(void) {
    static const pvr_init_params_t pvr_params = {
        /* 不透明、(修飾)、半透明、(修飾)、パンチスルー */
        .opb_sizes = {PVR_BINSIZE_32, PVR_BINSIZE_0, PVR_BINSIZE_32, PVR_BINSIZE_0, PVR_BINSIZE_0},
        .vertex_buf_size = 1216 * 1024,
        .opb_overflow_count = 3,
    };
    static state_t state = {
        .scene = {.display = DISPLAY_SOLID_WIRE, .partitioning = PART_FRACTIONAL_ODD, .adaptive = true, .cull = true,
                  .uniform_factor = 3.0f, .target_pixels = 24.0f},
        .auto_fly = true, .show_help = true, .fly_angle = 0.0f,
    };
    static render_stats_t stats;

    vid_set_mode(DM_640x480, PM_RGB565);
    terrain_build(terrain_progress);
    if (!textures_bake(texture_progress) || pvr_init(&pvr_params) < 0 || !render_init() || !hud_init()) {
        printf("initialization failed (free video memory: %lu bytes)\n", (unsigned long)pvr_mem_available());
        return 1;
    }
    printf("free video memory: %lu bytes\n", (unsigned long)pvr_mem_available());
    for (int i = 0; i < HELP_LINES; ++i)
        hud_set(ROW_HELP + i, "%s", help_lines[i]);
    auto_fly(&state, 0.0f, true);

    uint64_t last = timer_us_gettime64();
    for (;;) {
        const uint64_t now = timer_us_gettime64();
        const float dt = clampf((float)(now - last) * 1e-6f, 0.001f, 0.1f);
        last = now;
        if (!handle_input(&state, dt))
            break;
        update(&state, dt);
        update_hud(&state, &stats, dt); /* 数字は 1 つ前のフレームのもの */
        render_hull_stage(&state.scene, &stats);

        pvr_wait_ready();
        pvr_scene_begin();
        pvr_list_begin(PVR_LIST_OP_POLY);
        render_opaque(&state.scene, &stats);
        pvr_list_finish();
        pvr_list_begin(PVR_LIST_TR_POLY);
        render_wire();
        draw_hud(&state);
        pvr_list_finish();
        pvr_scene_finish();
    }
    pvr_shutdown();
    /* PC から転送したときは転送ツールへ、CD から起動したときは BIOS のメニューへ戻る */
    if (dcload_type == DCLOAD_TYPE_NONE)
        arch_set_exit_path(ARCH_EXIT_MENU);
    return 0;
}
