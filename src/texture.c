#include <kos.h>
#include <malloc.h>
#include <string.h>
#include "terrain.h"
#include "texture.h"

/* ミップマップの中で、s x s の絵が始まる位置 (画素数)。小さい絵から並び、先頭の 3 画素は空き */
static inline uint32_t mip_offset(uint32_t s) { return 3 + (s * s - 1) / 3; }
static inline uint32_t mip_bytes(uint32_t size) { return (mip_offset(size * 2) * 2 + 31) & ~31u; }

/* PVR が速く読める順番 (ツイドル形式) では、x と y のビットを交互に並べる */
static uint32_t spread_bits(uint32_t x) {
    uint32_t result = 0;
    for (int i = 0; i < 10; ++i)
        result |= (x >> i & 1) << (i * 2);
    return result;
}

static uint16_t *color, *light; /* 計算した絵。VRAM へ送ったら解放する */

static pvr_ptr_t upload(const uint16_t *pixels, uint32_t bytes) {
    const pvr_ptr_t texture = pvr_mem_malloc(bytes);
    if (texture)
        pvr_txr_load(pixels, texture, bytes);
    return texture;
}

/* ツイドル形式では、縮めた絵の 1 画素が、元の絵の連続した 4 画素にあたる */
static void build_mips(uint16_t *pixels, uint32_t size) {
    for (uint32_t s = size / 2; s > 0; s /= 2) {
        uint16_t *out = pixels + mip_offset(s);
        const uint16_t *in = pixels + mip_offset(s * 2);
        for (uint32_t i = 0; i < s * s; ++i, in += 4) {
            uint32_t r = 2, g = 2, b = 2;
            for (int k = 0; k < 4; ++k) {
                r += in[k] >> 11;
                g += in[k] >> 5 & 63;
                b += in[k] & 31;
            }
            out[i] = (uint16_t)((r >> 2) << 11 | (g >> 2) << 5 | b >> 2);
        }
    }
}

/* ---- 地形の色 ----------------------------------------------------------- */

static const vec3_t sand = {0.80f, 0.74f, 0.55f}, grass = {0.42f, 0.58f, 0.24f}, forest = {0.22f, 0.38f, 0.16f};
static const vec3_t rock = {0.50f, 0.46f, 0.42f}, snow = {0.95f, 0.96f, 0.99f};
static const vec3_t shallow = {0.16f, 0.56f, 0.62f}, deep = {0.04f, 0.17f, 0.34f};

/* 高さと傾きから地表の色を決める。wobble は境界線の揺らぎ */
static vec3_t albedo(float height, float slope, float wobble) {
    const float h = (height - SEA_LEVEL) / (1.0f - SEA_LEVEL);
    vec3_t c = v_lerp(grass, forest, smoothstepf(0.10f, 0.35f, h + wobble));
    c = v_lerp(sand, c, smoothstepf(0.015f, 0.05f, h));                       /* 海岸は砂浜 */
    c = v_lerp(c, rock, smoothstepf(0.16f, 0.34f, slope + wobble));           /* 急斜面は岩 */
    return v_lerp(c, snow, smoothstepf(0.52f, 0.64f, h + wobble * 2) * (1 - smoothstepf(0.35f, 0.60f, slope)));
}

static float hash01(uint32_t x, uint32_t y) {
    uint32_t h = x * 374761393u + y * 668265263u;
    h = (h ^ h >> 13) * 1274126177u;
    return (float)(h >> 16) * (1.0f / 65535.0f);
}

/* 高さマップの点 (x, z) での高さと傾き */
typedef struct { float h, dx, dz; } sample_t;

static sample_t sample_at(int x, int z) {
    const int x0 = x > 0 ? x - 1 : 0, x1 = x < HEIGHT_CELLS ? x + 1 : x;
    const int z0 = z > 0 ? z - 1 : 0, z1 = z < HEIGHT_CELLS ? z + 1 : z;
    const float k = HEIGHT_SCALE * HEIGHT_CELLS / WORLD_SIZE;
    return (sample_t){height_map[z][x], (height_map[z][x1] - height_map[z][x0]) * k / (float)(x1 - x0),
                      (height_map[z1][x] - height_map[z0][x]) * k / (float)(z1 - z0)};
}

/* 法線と光を高さマップから 1 画素ずつ計算して焼き込む。
 * 頂点の色を使わないので、分割の細かさが変わっても陰影は変わらない。 */
bool textures_bake(void (*progress)(float)) {
    const int size = COLOR_TEXTURE_SIZE, ratio = COLOR_TEXTURE_SIZE / LIGHT_TEXTURE_SIZE;
    static uint32_t bits[COLOR_TEXTURE_SIZE];
    color = memalign(32, mip_bytes(COLOR_TEXTURE_SIZE));
    light = memalign(32, mip_bytes(LIGHT_TEXTURE_SIZE));
    if (!color || !light)
        return false;
    for (int i = 0; i < size; ++i)
        bits[i] = spread_bits((uint32_t)i);
    memset(color, 0, 32);
    memset(light, 0, 32);
    uint16_t *color_top = color + mip_offset(COLOR_TEXTURE_SIZE), *light_top = light + mip_offset(LIGHT_TEXTURE_SIZE);

    const vec3_t sun = v_norm(v3(-0.55f, 0.62f, 0.35f));
    for (int y = 0; y < size; ++y) {
        const float fz = ((float)y + 0.5f) * HEIGHT_CELLS / (float)size;
        const int iz = (int)fz;
        const float tz = fz - (float)iz;
        for (int x = 0; x < size; ++x) {
            const float fx = ((float)x + 0.5f) * HEIGHT_CELLS / (float)size;
            const int ix = (int)fx;
            const float tx = fx - (float)ix;
            const sample_t a = sample_at(ix, iz), b = sample_at(ix + 1, iz);
            const sample_t c = sample_at(ix, iz + 1), d = sample_at(ix + 1, iz + 1);
            const float h = lerpf(lerpf(a.h, b.h, tx), lerpf(c.h, d.h, tx), tz);
            const float dx = lerpf(lerpf(a.dx, b.dx, tx), lerpf(c.dx, d.dx, tx), tz);
            const float dz = lerpf(lerpf(a.dz, b.dz, tx), lerpf(c.dz, d.dz, tx), tz);
            const vec3_t n = h < SEA_LEVEL ? v3(0, 1, 0) : v_norm(v3(-dx, 1, -dz));
            const float ndl = fmaxf(v_dot(n, sun), 0);
            const uint32_t position = bits[y] | bits[x] << 1;

            vec3_t rgb;
            if (h < SEA_LEVEL) { /* 水面: 深いほど暗い */
                rgb = v_lerp(shallow, deep, sqrtf(clampf((SEA_LEVEL - h) / 0.12f, 0, 1)));
            } else {
                const float grain = hash01((uint32_t)x, (uint32_t)y) - 0.5f;
                const float patchy = hash01((uint32_t)x >> 2, (uint32_t)y >> 2) - 0.5f;
                rgb = albedo(h, 1 - n.y, grain * 0.03f + patchy * 0.015f);
                const float bright = 1 + grain * 0.12f + patchy * 0.06f;
                rgb = v3(rgb.x * (0.44f + 0.84f * ndl) * bright, rgb.y * (0.48f + 0.78f * ndl) * bright,
                         rgb.z * (0.56f + 0.66f * ndl) * bright);
            }
            const uint32_t argb = pack_argb(1, rgb.x, rgb.y, rgb.z);
            color_top[position] = (uint16_t)((argb >> 19 & 31) << 11 | (argb >> 10 & 63) << 5 | (argb >> 3 & 31));

            if (x % ratio == ratio / 2 && y % ratio == ratio / 2) {
                const uint32_t v = (uint32_t)(clampf(0.35f + 0.65f * ndl, 0, 1) * 63.0f);
                light_top[bits[y / ratio] | bits[x / ratio] << 1] = (uint16_t)((v >> 1) << 11 | v << 5 | v >> 1);
            }
        }
        if (y % 32 == 0)
            progress((float)y / (float)size);
    }
    build_mips(color, COLOR_TEXTURE_SIZE);
    build_mips(light, LIGHT_TEXTURE_SIZE);
    return true;
}

/* ---- ワイヤーフレーム ---------------------------------------------------- */

/* PVR には線を描く機能がない。そこで、三角形の 3 頂点に (0,0) (1,0) (0,1) の UV を割り当て、
 * 縁だけが塗られたテクスチャを貼って、辺が見えるようにする。
 * 縮小用の絵にもそれぞれ約 1 画素の線を引くので、三角形の大きさが違っても線の太さがそろう。 */
static bool make_wire(textures_t *t) {
    static uint16_t pixels[WIRE_TEXTURE_SIZE * WIRE_TEXTURE_SIZE * 4 / 3 + 32] __attribute__((aligned(32)));
    for (int s = WIRE_TEXTURE_SIZE; s > 0; s /= 2) {
        uint16_t *level = pixels + mip_offset((uint32_t)s);
        for (int y = 0; y < s; ++y) {
            for (int x = 0; x < s; ++x) {
                const float u = (float)x + 0.5f, v = (float)y + 0.5f;
                const float d = fminf(fminf(u, v), ((float)s - u - v) * 0.7071f); /* 一番近い辺までの距離 */
                const float a = clampf(1.6f - d, 0, 1) * (s <= 4 ? 0.6f : 1.0f);
                level[spread_bits((uint32_t)y) | spread_bits((uint32_t)x) << 1] = (uint16_t)((uint32_t)(a * 15.0f) << 12 | 0xfff);
            }
        }
    }
    t->wire = upload(pixels, mip_bytes(WIRE_TEXTURE_SIZE));
    return t->wire != NULL;
}

bool textures_upload(textures_t *t) {
    t->color = upload(color, mip_bytes(COLOR_TEXTURE_SIZE));
    t->light = upload(light, mip_bytes(LIGHT_TEXTURE_SIZE));
    free(color);
    free(light);
    return t->color && t->light && make_wire(t);
}
