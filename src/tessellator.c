/* 四角形パッチの分割。
 *
 *   +--+--+--+--+   外周の点の数は辺ごとの分割数 (edges)、内側の格子は内部の分割数 (inside) で決まる。
 *   |\ |\ | /| /|   内側の格子は普通に三角形へ分け、
 *   +--+--+--+--+   外周と内側の間は、点の数が違ってもすき間なくつながるように縫い合わせる。 */
#include "tessellator.h"

float tess_max_factor(partitioning_t mode) {
    return mode == PART_FRACTIONAL_ODD ? MAX_TESS_FACTOR - 1 : MAX_TESS_FACTOR;
}

/* 分割数を、モードに合わせた区間の数へ切り上げる */
static int segment_count(float factor, partitioning_t mode) {
    int n = (int)factor;
    n += (float)n < factor;
    switch (mode) {
    case PART_FRACTIONAL_EVEN:
        return n < 2 ? 2 : (n + 1) & ~1;
    case PART_FRACTIONAL_ODD:
        return n | 1;
    case PART_POW2: {
        int p = 1;
        while (p < n)
            p *= 2;
        return p;
    }
    default:
        return n;
    }
}

/* 辺を分割する位置 (0..1) を求める。
 * integer / pow2 は等間隔。fractional は、中央の区間の長さを 1/factor にして、余りを両端の短い区間にする。
 * 分割数が増えると、新しい点が端から生まれてなめらかに動く。
 * 中央に対して対称で、分割数だけで決まるので、隣のパッチとも一致する。 */
static __attribute__((noinline)) int place_points(float factor, partitioning_t mode, float *t) {
    const int n = segment_count(factor, mode);
    const bool fractional = mode == PART_FRACTIONAL_EVEN || mode == PART_FRACTIONAL_ODD;
    const float step = 1.0f / (fractional ? fmaxf(factor, (float)(n > 2 ? n - 2 : n)) : (float)n);
    for (int i = 1; i < n; ++i)
        t[i] = 0.5f + ((float)i - (float)n * 0.5f) * step;
    t[0] = 0.0f;
    t[n] = 1.0f;
    return n;
}

typedef struct { int edges[4], inside[2]; bool simple; float inside_factor[2]; } segments_t;

static segments_t count_segments(const patch_constants_t *c, partitioning_t mode) {
    segments_t s = {.simple = true};
    for (int i = 0; i < 4; ++i) {
        s.edges[i] = segment_count(c->edges[i], mode);
        s.simple = s.simple && s.edges[i] == 1;
    }
    for (int i = 0; i < 2; ++i) {
        s.inside_factor[i] = c->inside[i];
        s.inside[i] = segment_count(c->inside[i], mode);
        s.simple = s.simple && s.inside[i] == 1;
    }
    /* どこかが 2 つ以上に分かれるなら、内側にも点が要る (D3D の仕様と同じ考え方) */
    for (int i = 0; i < 2 && !s.simple; ++i) {
        if (s.inside[i] == 1) {
            s.inside_factor[i] = mode == PART_FRACTIONAL_ODD ? 1.001f : 2.0f;
            s.inside[i] = segment_count(s.inside_factor[i], mode);
        }
    }
    return s;
}

static int triangles_of(const segments_t *s) {
    if (s->simple)
        return 2;
    const int nu = s->inside[0], nv = s->inside[1];
    return 2 * (nu - 2) * (nv - 2)                                       /* 内側の格子 */
         + s->edges[0] + s->edges[1] + s->edges[2] + s->edges[3] + 2 * (nu - 2) + 2 * (nv - 2); /* 外周 */
}

int tess_count_triangles(const patch_constants_t *constants, partitioning_t mode) {
    const segments_t s = count_segments(constants, mode);
    return triangles_of(&s);
}

static int add_point(tess_output_t *o, float u, float v) {
    o->points[o->point_count].u = u;
    o->points[o->point_count].v = v;
    return o->point_count++;
}

static inline void add_vertex(tess_output_t *o, int point, int corner) {
    o->strip[o->strip_count++] = (strip_vertex_t){(uint16_t)point, (uint8_t)corner, 0};
}

static inline void end_strip(tess_output_t *o) { o->strip[o->strip_count - 1].end = 1; }

/* 点の列。i 番目の点の番号は first + stride * i。辺では両端がパッチの角になる */
typedef struct { const float *t; int count, first, stride, begin, end; } side_t;

static inline int side_point(const side_t *s, int i) {
    return i == 0 ? s->begin : i == s->count - 1 ? s->end : s->first + s->stride * i;
}

/* 2 本の点の列 a, b の間を、1 本のストリップで縫い合わせる。
 * a を偶数番目、b を奇数番目に置くと三角形の向きがそろう。同じ側を続けて進めるときは、反対側の点をもう一度送る。 */
static void stitch(tess_output_t *o, const side_t *a, const side_t *b) {
    int i = 0, j = 0, ca = 0, cb = 1;
    bool last_is_b = true;
    add_vertex(o, side_point(a, 0), ca);
    add_vertex(o, side_point(b, 0), cb);
    while (i < a->count - 1 || j < b->count - 1) {
        /* 次の区間の中央が手前にある側を進める */
        const bool advance_a = j == b->count - 1 ||
            (i < a->count - 1 && a->t[i] + a->t[i + 1] <= b->t[j] + b->t[j + 1]);
        const int corner = 3 - ca - cb; /* いまの 2 点が使っていない番号 */
        if (advance_a) {
            if (!last_is_b)
                add_vertex(o, side_point(b, j), cb);
            add_vertex(o, side_point(a, ++i), ca = corner);
        } else {
            if (last_is_b)
                add_vertex(o, side_point(a, i), ca);
            add_vertex(o, side_point(b, ++j), cb = corner);
        }
        last_is_b = !advance_a;
    }
    end_strip(o);
}

void tessellate(const patch_constants_t *constants, partitioning_t mode, tess_output_t *o) {
    const segments_t s = count_segments(constants, mode);
    o->point_count = o->strip_count = 0;
    o->triangle_count = triangles_of(&s);

    /* パッチの角: 0..3 番 */
    for (int i = 0; i < 4; ++i)
        add_point(o, (float)(i & 1), (float)(i >> 1));
    if (s.simple) {
        add_vertex(o, 0, 0);
        add_vertex(o, 2, 1);
        add_vertex(o, 1, 2);
        add_vertex(o, 3, 0);
        end_strip(o);
        return;
    }

    /* 外周の点 */
    static const uint8_t ends[4][2] = {{0, 2}, {0, 1}, {1, 3}, {2, 3}};
    float t[4][MAX_TESS_FACTOR + 1];
    side_t outer[4];
    for (int e = 0; e < 4; ++e) {
        const int n = place_points(constants->edges[e], mode, t[e]);
        outer[e] = (side_t){t[e], n + 1, o->point_count - 1, 1, ends[e][0], ends[e][1]};
        for (int i = 1; i < n; ++i) {
            if (e & 1)
                add_point(o, t[e][i], e == 3 ? 1.0f : 0.0f);
            else
                add_point(o, e == 2 ? 1.0f : 0.0f, t[e][i]);
        }
    }

    /* 内側の格子の点: (nu - 1) x (nv - 1) 個 */
    float tu[MAX_TESS_FACTOR + 1], tv[MAX_TESS_FACTOR + 1];
    const int nu = place_points(s.inside_factor[0], mode, tu), nv = place_points(s.inside_factor[1], mode, tv);
    const int w = nu - 1, h = nv - 1, base = o->point_count;
    for (int j = 1; j <= h; ++j)
        for (int i = 1; i <= w; ++i)
            add_point(o, tu[i], tv[j]);

    for (int j = 0; j < h - 1 && w > 1; ++j) {
        int corner = 0;
        for (int i = 0; i < w; ++i) {
            add_vertex(o, base + j * w + i, corner);
            corner = corner == 2 ? 0 : corner + 1;
            add_vertex(o, base + (j + 1) * w + i, corner);
            corner = corner == 2 ? 0 : corner + 1;
        }
        end_strip(o);
    }

    /* 外周と内側を縫い合わせる */
    const int top = base + (h - 1) * w;
    const side_t inner[4] = {
        {tv + 1, h, base, w, base, top},                  /* u = 0 側 */
        {tu + 1, w, base, 1, base, base + w - 1},         /* v = 0 側 */
        {tv + 1, h, base + w - 1, w, base + w - 1, top + w - 1}, /* u = 1 側 */
        {tu + 1, w, top, 1, top, top + w - 1},            /* v = 1 側 */
    };
    stitch(o, &inner[0], &outer[0]);
    stitch(o, &outer[1], &inner[1]);
    stitch(o, &outer[2], &inner[2]);
    stitch(o, &inner[3], &outer[3]);
}
