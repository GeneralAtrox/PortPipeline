/* How far 2D art may be sampled when a frame is drawn finer than the console's: a picture cut from a larger texture.
 *
 * At the console's own size a pixel centre never comes nearer a picture's edge than the console sampled. Drawn finer, the
 * outer pixels do, and the bilinear filter blends in the texels beside the picture: the next glyph of a font sheet, or
 * whatever lies there in texture memory, as a hairline along the edge. So each picture is sampled no nearer its edge than
 * the middle of its own outer texels. A renderer hands over two triangles; if they are one rectangle on the screen that
 * shows one rectangle of the texture, it gets the limits to clamp its texture coordinates to.
 *   - An edge on which another picture of the same draw carries the texture on is left open: tiles cut from one picture
 *     still join without a seam.
 *   - Art whose coordinates are already pulled in by half a texel stays as it is.
 *   - A picture under a texel wide is sampled in its middle.
 *   - A rotated or sheared quad, a lone triangle, coordinates outside 0..1 and a span of the whole texture are not
 *     pictures here: the caller keeps what it did.
 * Whether a frame is finer than the console's, the texture bilinear and the draw flat is the caller's to know; at the
 * console's own size it must not ask. Used by the Dreamcast, GameCube and Xbox renderers. Nothing here knows a console
 * or a graphics API.
 * Nearest existing: pvr_states.c's sampler address modes - they stop at the texture's own edge, not at a picture's. */
#ifndef UV_CLAMP_H
#define UV_CLAMP_H
#include <math.h>
#include <string.h>

#define UV_JOIN_REACH 128u /* how many later quads of a draw are looked at for a joined edge: a row or more of tiles */
#define UV_TEXEL_SLOP 0.0625f /* rounding of a texel coordinate */
#define UV_OPEN 65536.0f /* the limit of an open edge: far outside any texture, and safe to interpolate */

/* A rectangle on the screen. box[a]: its low and high edge on screen axis a (0 x, 1 y). uv[t]: texture coordinate t, in
 * texels, at the low and at the high edge of the screen axis it follows, along[t]. open: a bit (1 << (2 * t + edge)) for
 * each edge on which the texture carries on. */
typedef struct UvQuad {
    float box[2][2], uv[2][2];
    unsigned along[2], open;
} UvQuad;

static __inline int uv_near(float a, float b, float slop) { return a - b <= slop && b - a <= slop; }

/* corner: two triangles' x, y (any unit, y up or down), u, v (0..1 across the texture); size: the texture in texels.
 * 1 if they are one picture, inside the texture and smaller than it. */
static __inline int uv_quad_read(const float corner[6][4], const float size[2], UvQuad *q)
{
    unsigned at[6] = {0}, missing[2];
    float t[4][2] = {{0}};
    for (unsigned a = 0; a < 2u; a++) {
        float lo = corner[0][a], hi = lo, slop;
        for (unsigned i = 1; i < 6u; i++) {
            lo = corner[i][a] < lo ? corner[i][a] : lo;
            hi = corner[i][a] > hi ? corner[i][a] : hi;
        }
        if (!(hi > lo) || !(hi - lo < 1.0e30f)) return 0;
        slop = (hi - lo) / 1024.0f;
        for (unsigned i = 0; i < 6u; i++) {
            if (uv_near(corner[i][a], hi, slop)) at[i] |= 1u << a;
            else if (!uv_near(corner[i][a], lo, slop)) return 0;
        }
        q->box[a][0] = lo;
        q->box[a][1] = hi;
    }
    for (unsigned k = 0; k < 2u; k++) missing[k] = 15u ^ (1u << at[3u * k] | 1u << at[3u * k + 1u] | 1u << at[3u * k + 2u]);
    if (missing[0] * missing[1] != 8u) return 0; /* each lacks one corner, and they are opposite ones */
    for (unsigned i = 0; i < 6u; i++)
        for (unsigned a = 0; a < 2u; a++) {
            float v = corner[i][2u + a] * size[a];
            if (!(corner[i][2u + a] >= -1.0e-4f && corner[i][2u + a] <= 1.0001f)) return 0;
            if (i >= 3u && 1u << at[i] != missing[0] && !uv_near(v, t[at[i]][a], UV_TEXEL_SLOP)) return 0;
            if (i < 3u || 1u << at[i] == missing[0]) t[at[i]][a] = v;
        }
    for (unsigned a = 0; a < 2u; a++) {
        int x = uv_near(t[0][a], t[2][a], UV_TEXEL_SLOP) && uv_near(t[1][a], t[3][a], UV_TEXEL_SLOP);
        int y = uv_near(t[0][a], t[1][a], UV_TEXEL_SLOP) && uv_near(t[2][a], t[3][a], UV_TEXEL_SLOP);
        if (!x && !y) return 0;
        q->along[a] = x && y ? 2u : x ? 0u : 1u; /* 2: one value all over, its axis is the one the other leaves */
    }
    if (q->along[0] == 2u) q->along[0] = q->along[1] == 2u ? 0u : 1u - q->along[1];
    if (q->along[1] == 2u) q->along[1] = 1u - q->along[0];
    if (q->along[0] == q->along[1]) return 0;
    for (unsigned a = 0; a < 2u; a++) {
        q->uv[a][0] = t[0][a];
        q->uv[a][1] = t[q->along[a] ? 2u : 1u][a];
        if (fabsf(q->uv[a][1] - q->uv[a][0]) >= size[a] - UV_TEXEL_SLOP) return 0;
    }
    q->open = 0;
    return 1;
}

/* Texture coordinate t of q's picture carried on to a place on the screen axis it follows */
static __inline float uv_quad_at(const UvQuad *q, unsigned t, float place)
{
    const float *b = q->box[q->along[t]];
    return q->uv[t][0] + (q->uv[t][1] - q->uv[t][0]) * (place - b[0]) / (b[1] - b[0]);
}

/* Opens the edges on which a and b, two quads of one draw, show one picture carried on. */
static __inline void uv_quad_join(UvQuad *a, UvQuad *b)
{
    if (a->along[0] != b->along[0]) return;
    for (unsigned t = 0; t < 2u; t++) {
        unsigned s = a->along[t], o = 1u - t, e;
        const float *p = a->box[s], *q = b->box[s], *c = a->box[1u - s], *d = b->box[1u - s];
        float w = p[1] - p[0] < q[1] - q[0] ? p[1] - p[0] : q[1] - q[0], h = c[1] - c[0] < d[1] - d[0] ? c[1] - c[0] : d[1] - d[0];
        if (uv_near(p[1], q[0], w / 64.0f)) e = 1u; /* a, then b */
        else if (uv_near(p[0], q[1], w / 64.0f)) e = 0;
        else continue;
        h /= 64.0f;
        if ((a->uv[t][1] > a->uv[t][0]) != (b->uv[t][1] > b->uv[t][0]) || !uv_near(a->uv[t][e], b->uv[t][1u - e], 0.125f) ||
            !uv_near(uv_quad_at(b, o, c[0]), a->uv[o][0], 0.125f) || !uv_near(uv_quad_at(b, o, c[1]), a->uv[o][1], 0.125f))
            continue;
        if (d[0] <= c[0] + h && d[1] >= c[1] - h) a->open |= 1u << (2u * t + e);
        if (c[0] <= d[0] + h && c[1] >= d[1] - h) b->open |= 1u << (2u * t + 1u - e);
    }
}

static __inline void uv_quads_join(UvQuad *q, unsigned n)
{
    for (unsigned i = 0; i < n; i++)
        for (unsigned j = i + 1u; j < n && j - i <= UV_JOIN_REACH; j++) uv_quad_join(&q[i], &q[j]);
}

/* The lowest texel coordinate a picture that starts at `edge` is sampled at: the middle of its first texel, no more than
 * half a texel in and never outside the picture. */
static __inline float uv_inset(float edge)
{
    float middle = (float)ceil((double)(edge - 0.5f - UV_TEXEL_SLOP)) + 0.5f;
    middle = middle < edge + 0.5f ? middle : edge + 0.5f;
    return middle > edge ? middle : edge;
}

/* lim: the lowest u, v and the highest u, v to sample, 0..1 across the texture; -UV_OPEN or UV_OPEN on an open edge */
static __inline void uv_quad_limits(const UvQuad *q, const float size[2], float lim[4])
{
    for (unsigned t = 0; t < 2u; t++) {
        unsigned low = q->uv[t][0] <= q->uv[t][1] ? 0u : 1u;
        float lo = q->uv[t][low], hi = q->uv[t][1u - low], a = uv_inset(lo), b = -uv_inset(-hi);
        if (a > b) a = b = 0.5f * (lo + hi);
        lim[t] = q->open >> (2u * t + low) & 1u ? -UV_OPEN : a / size[t];
        lim[t + 2u] = q->open >> (2u * t + 1u - low) & 1u ? UV_OPEN : b / size[t];
    }
}
#endif
