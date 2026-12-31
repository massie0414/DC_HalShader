#include <stdint.h>
#include "terrain.h"

float height_map[HEIGHT_SIZE][HEIGHT_SIZE];
patch_t terrain_patches[PATCH_COUNT];
static uint8_t perm[512];

/* ---- 2 次元のパーリンノイズ ---------------------------------------------- */

static void init_noise(uint32_t seed) {
    for (int i = 0; i < 256; ++i)
        perm[i] = (uint8_t)i;
    for (int i = 255; i > 0; --i) {
        seed = seed * 1103515245u + 12345u;
        const int j = (int)((seed >> 16 & 0x7fff) % (uint32_t)(i + 1));
        const uint8_t t = perm[i];
        perm[i] = perm[j];
        perm[j] = t;
    }
    for (int i = 0; i < 256; ++i)
        perm[256 + i] = perm[i];
}

static inline float fade(float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); }

static inline float grad(int hash, float x, float y) {
    static const float g[8][2] = {{1, 1}, {-1, 1}, {1, -1}, {-1, -1}, {1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    return g[hash & 7][0] * x + g[hash & 7][1] * y;
}

/* 戻り値はおよそ -1..1。x, y は 0 以上 */
static float noise(float x, float y) {
    const int xi = (int)x, yi = (int)y;
    const float xf = x - (float)xi, yf = y - (float)yi, u = fade(xf), v = fade(yf);
    const int a = perm[xi & 255] + (yi & 255), b = perm[(xi + 1) & 255] + (yi & 255);
    return lerpf(lerpf(grad(perm[a], xf, yf), grad(perm[b], xf - 1, yf), u),
                 lerpf(grad(perm[a + 1], xf, yf - 1), grad(perm[b + 1], xf - 1, yf - 1), u), v);
}

/* 周波数を 2 倍、振幅を半分にしながら重ねる */
static float fbm(float x, float y, int octaves) {
    float sum = 0, amplitude = 1, total = 0;
    for (int i = 0; i < octaves; ++i) {
        sum += noise(x, y) * amplitude;
        total += amplitude;
        x = x * 2 + 5.3f;
        y = y * 2 + 2.9f;
        amplitude *= 0.5f;
    }
    return sum / total;
}

/* |noise| を反転させて、鋭い尾根を作る */
static float ridged(float x, float y, int octaves) {
    float sum = 0, amplitude = 0.5f, total = 0, weight = 1;
    for (int i = 0; i < octaves; ++i) {
        float ridge = 1 - fabsf(noise(x, y));
        ridge *= ridge * weight;
        weight = clampf(ridge * 1.5f, 0, 1);
        sum += ridge * amplitude;
        total += amplitude;
        x = x * 2 + 3.7f;
        y = y * 2 + 1.3f;
        amplitude *= 0.5f;
    }
    return sum / total;
}

/* 地形の形。x, y は 0..1 (DX12 版と同じ考え方で、起動を速くするため重ねる回数を減らしている) */
static float terrain_function(float x, float y) {
    const float wx = x + 0.08f * fbm(x * 2 + 11.3f, y * 2 + 4.7f, 2), wy = y + 0.08f * fbm(x * 2 + 37.1f, y * 2 + 19.9f, 2);
    const float hills = fbm(wx * 3 + 1, wy * 3 + 1, 4) * 0.5f + 0.5f;
    const float ridges = ridged(wx * 2.5f + 31, wy * 2.5f + 17, 5);
    const float mask = smoothstepf(0.35f, 0.65f, fbm(x * 1.3f + 7, y * 1.3f + 3, 2) * 0.5f + 0.5f);
    const float h = hills * 0.35f + ridges * (0.3f + 0.7f * mask) * 0.65f;
    /* 外周を海に沈めて、島にする */
    const float edge = fminf(fminf(x, 1 - x), fminf(y, 1 - y));
    return h * (0.1f + 0.9f * smoothstepf(0, 0.2f, edge));
}

/* ---- 制御点 (頂点シェーダーの仕事) --------------------------------------- */

static control_point_t control_point(int gx, int gz) {
    const float x = (float)gx, z = (float)gz;
    return (control_point_t){
        .world = {x * PATCH_SIZE - WORLD_SIZE * 0.5f, terrain_height(x, z), z * PATCH_SIZE - WORLD_SIZE * 0.5f},
        .grid_x = x, .grid_z = z,
    };
}

static void build_patches(void) {
    for (int gz = 0; gz < GRID_SIZE; ++gz) {
        for (int gx = 0; gx < GRID_SIZE; ++gx) {
            patch_t *patch = &terrain_patches[gz * GRID_SIZE + gx];
            for (int i = 0; i < 4; ++i)
                patch->points[i] = control_point(gx + (i & 1), gz + (i >> 1));
            float lo = 1, hi = SEA_LEVEL;
            for (int z = 0; z <= TEXELS_PER_PATCH; ++z) {
                const float *row = &height_map[gz * TEXELS_PER_PATCH + z][gx * TEXELS_PER_PATCH];
                for (int x = 0; x <= TEXELS_PER_PATCH; ++x) {
                    lo = fminf(lo, row[x]);
                    hi = fmaxf(hi, row[x]);
                }
            }
            patch->min_y = fmaxf(lo, SEA_LEVEL) * HEIGHT_SCALE;
            patch->max_y = hi * HEIGHT_SCALE;
        }
    }
}

void terrain_build(void (*progress)(float)) {
    float lo = 1e9f, hi = -1e9f;
    init_noise(TERRAIN_SEED);
    for (int z = 0; z < HEIGHT_SIZE; ++z) {
        for (int x = 0; x < HEIGHT_SIZE; ++x) {
            const float h = terrain_function((float)x / HEIGHT_CELLS, (float)z / HEIGHT_CELLS);
            height_map[z][x] = h;
            lo = fminf(lo, h);
            hi = fmaxf(hi, h);
        }
        if (z % 16 == 0)
            progress((float)z / HEIGHT_SIZE);
    }
    /* 0..1 にそろえ、低い所をなだらかに、高い所を険しくする */
    for (int z = 0; z < HEIGHT_SIZE; ++z)
        for (int x = 0; x < HEIGHT_SIZE; ++x)
            height_map[z][x] = powf(clampf((height_map[z][x] - lo) / (hi - lo), 0, 1), 1.4f);
    build_patches();
}
