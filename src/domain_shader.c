/* ドメインシェーダー。DX12 版の TerrainDS.hlsl に対応する。 */
#include <kos.h>
#include "domain_shader.h"
#include "hull_shader.h"
#include "terrain.h"

void domain_shader(const patch_t *patch, const tess_output_t *tess, domain_output_t *output, vec3_t *world) {
    /* 制御点の座標を補間せず、「[0] の整数のグリッド座標 + (u, v)」で位置を決める。
     * 共有する辺の上の点が、どちらのパッチからでもまったく同じ値になり、クラックを防げる。 */
    const control_point_t *origin = hs_main(patch, 0);
    for (int i = 0; i < tess->point_count; ++i) {
        const float gx = origin->grid_x + tess->points[i].u;
        const float gz = origin->grid_z + tess->points[i].v;

        /* 高さマップで頂点を持ち上げる (ディスプレイスメントマッピング) */
        float x = gx * PATCH_SIZE - WORLD_SIZE * 0.5f;
        float y = terrain_height(gx, gz);
        float z = gz * PATCH_SIZE - WORLD_SIZE * 0.5f;
        if (world)
            world[i] = v3(x, y, z);

        mat_trans_single(x, y, z); /* 行列をかけて w で割る。z は 1/w になる */
        output[i] = (domain_output_t){x, y, z, gx * (1.0f / GRID_SIZE), gz * (1.0f / GRID_SIZE)};
    }
}
