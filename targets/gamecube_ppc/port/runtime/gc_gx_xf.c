/* XF for one vertex, on the host's CPU: the position matrix (XF memory at its row, per vertex or from MATRIXINDEX_A
 * 0x1018), the projection (0x1020..0x1025, 0x1026 perspective or orthographic), the two colour channels (channel
 * control 0x100e..0x1011, material 0x100c/d, ambient 0x100a/b, lights from 0x0600) and the texture coordinate
 * generators (0x1040 + n, the texture matrix rows, the dual-texture post matrices from 0x0500 when 0x1012 is on).
 *
 * GX's projection puts depth in [-w, 0] (near to far); Direct3D's is [0, w], so w is added to z. The viewport
 * (0x101a..0x101f) is the device side's (gc_gx_d3d.c).
 *
 * Nearest existing: none in the kits (the Xbox 360's vertex shaders run on the GPU as the game wrote them). */
#include "host_libm.h"
#include <float.h>
#include <math.h>
#include <emmintrin.h>
#include <string.h>
#include "gc_gx_fcap.h"
#include "gc_gx_display.h"

f32 gx_xf_f(u32 addr)
{
    union { u32 w; f32 f; } v;
    v.w = addr < sizeof g_gx.xf / sizeof g_gx.xf[0] ? g_gx.xf[addr] : 0u;
    return v.f;
}

/* Matrix row indices are bounded by the six-bit selectors in the vertex and XF registers. */
static __forceinline f32 matrix_word(u32 at)
{
    union { u32 w; f32 f; } v;
    v.w = g_gx.xf[at];
    return v.f;
}

static __forceinline f32 row4(u32 at, const f32 *v)
{
    return matrix_word(at) * v[0] + matrix_word(at + 1) * v[1] + matrix_word(at + 2) * v[2] + matrix_word(at + 3) * v[3];
}

static __forceinline f32 row3(u32 at, const f32 *v)
{
    return matrix_word(at) * v[0] + matrix_word(at + 1) * v[1] + matrix_word(at + 2) * v[2];
}
static u32 chan(u32 rgba, u32 i) { return rgba >> (24u - 8u * i) & 0xFFu; }
static f32 dot3(const f32 *a, const f32 *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

/* XF uses the direction as the spot axis or specular half vector. Keep zero directions
 * zero (point lights) and avoid overflow when normalizing large directional vectors. */
double gx_xf_light_unit(f32 *v)
{
    /* The squared length is nonnegative. Use the x64 scalar square root
     * directly, keeping double precision through the reciprocal. */
    double sq = (double)v[0] * v[0] + (double)v[1] * v[1] + (double)v[2] * v[2];
    double len = _mm_cvtsd_f64(_mm_sqrt_sd(_mm_setzero_pd(), _mm_set_sd(sq)));
    if (!(len > 0.0) || len > DBL_MAX) {
        v[0] = v[1] = v[2] = 0.0f;
        return 0.0;
    }
    double inv = 1.0 / len;
    for (u32 i = 0; i < 3; i++) v[i] = (f32)(v[i] * inv);
    return len;
}

/* The light record has RGBA at word 3, then cosine and distance coefficients, position and direction. */
static f32 light_factor(u32 at, u32 ctrl, const f32 *pos, const f32 *normal)
{
    u32 diffuse = ctrl >> 7 & 3u, attenuation = ctrl >> 9 & 3u;
    f32 l[3], lambert, factor = 1.0f;
    if (!diffuse && !(attenuation & 1u)) return 1.0f;

    for (u32 i = 0; i < 3; i++) l[i] = gx_xf_f(at + 10u + i) - pos[i];
    double distance = gx_xf_light_unit(l);
    if (distance == 0.0 && !(attenuation & 1u)) memcpy(l, normal, sizeof l);
    lambert = dot3(l, normal);

    if (attenuation & 1u) {
        f32 direction[3], coeff[3], angle;
        for (u32 i = 0; i < 3; i++) {
            direction[i] = gx_xf_f(at + 13u + i);
            coeff[i] = gx_xf_f(at + 7u + i);
        }
        gx_xf_light_unit(direction);
        if (attenuation == 1u) { /* specular: both polynomials use the half-angle cosine */
            angle = lambert >= 0.0f ? fmaxf(0.0f, dot3(direction, normal)) : 0.0f;
            distance = angle;
            if (diffuse) gx_xf_light_unit(coeff);
        } else {
            angle = fmaxf(0.0f, dot3(l, direction));
        }
        f32 numerator = fmaxf(0.0f, gx_xf_f(at + 4u) + angle * (gx_xf_f(at + 5u) + angle * gx_xf_f(at + 6u)));
        double denominator = coeff[0] + distance * (coeff[1] + distance * coeff[2]);
        factor = denominator != 0.0 ? (f32)(numerator / denominator) : (numerator > 0.0f ? 1.0f : 0.0f);
    }
    if (diffuse == 1u) factor *= lambert;
    else if (diffuse == 2u) factor *= fmaxf(0.0f, lambert);
    return factor;
}

/* RGB and alpha each select their own ambient, material and light mask. */
static void channel(const GxIn *in, u32 c, const f32 *pos, const f32 *n, u8 *out)
{
    static const u8 white[4] = {255, 255, 255, 255};
    u32 colors = in->has >> 1 & 3u;
    const u8 *vertex = white;
    if (colors == 3u || (colors == 1u && c == 0u)) vertex = in->col[c];
    else if (colors == 2u && c == 0u) vertex = in->col[1];
    /* Identical controls select the same light factors and material sources.
     * Process RGBA together in that case, in the original per-light order. */
    u32 rgb = g_gx.xf[0x100Eu + c], alpha = g_gx.xf[0x1010u + c];
    for (u32 first = 0, end; first < 4; first = end) {
        u32 ctrl = first ? alpha : rgb;
        end = first || rgb == alpha ? 4u : 3u;
        u32 mat = g_gx.xf[0x100Cu + c], amb = g_gx.xf[0x100Au + c];
        u32 mask = (ctrl >> 2 & 15u) | (ctrl >> 7 & 0xF0u);
        f32 lit[4];
        for (u32 i = first; i < end; i++) out[i] = (u8)((ctrl & 1u) ? vertex[i] : chan(mat, i));
#ifdef GC_REPLAY_TESTS
        if (gx_replay_plant == 3) continue;
#endif
        if (!(ctrl & 2u)) continue;
        for (u32 i = first; i < end; i++) lit[i] = (f32)((ctrl & 64u) ? vertex[i] : chan(amb, i));
        for (u32 l = 0; mask; l++, mask >>= 1) {
            u32 at = 0x600u + 16u * l;
            f32 factor;
            if (!(mask & 1u)) continue;
            factor = light_factor(at, ctrl, pos, n);
            /* Each light contributes rounded signed channel units. Clamp only the
             * sum so a signed diffuse term can cancel a preceding positive one. */
            for (u32 i = first; i < end; i++) lit[i] += nearbyintf((f32)chan(g_gx.xf[at + 3u], i) * factor);
        }
        for (u32 i = first; i < end; i++) {
            u32 weight = !(lit[i] > 0.0f) ? 0u : lit[i] >= 255.0f ? 255u : (u32)lit[i];
            out[i] = (u8)((out[i] * (weight + (weight >> 7))) >> 8);
        }
    }
}

/* Emboss (type 1): the source generator's coordinates moved by the light's direction in the vertex's tangent space,
 * (dot(L, T), dot(L, B), 0): L the unit vector from the view-space position to the light (bits 15..17), T and B the
 * vertex's NBT second and third vectors through the normal matrix (nm) */
static void emboss(const GxIn *in, const GxVtx *out, u32 info, u32 channel_index, const f32 *pos, u32 nm, f32 *uv)
{
    u32 at = 0x600u + 16u * (info >> 15 & 7u);
    f32 l[3], t[3], b[3], len;
    u32 source = info >> 12 & 7u;
    if (source < channel_index) memcpy(uv, out->uv[source], sizeof out->uv[0]);
    else memset(uv, 0, sizeof out->uv[0]); /* a self/forward reference reads zero */
    if (!(in->has & 8u)) return;
    for (u32 i = 0; i < 3; i++) l[i] = gx_xf_f(at + 10u + i) - pos[i];
    len = sqrtf(dot3(l, l));
    if (len > 0.0f)
        for (u32 i = 0; i < 3; i++) l[i] /= len;
    for (u32 r = 0; r < 3; r++) t[r] = row3(nm + 3u * r, in->nbt[0]), b[r] = row3(nm + 3u * r, in->nbt[1]);
    uv[0] += dot3(l, t), uv[1] += dot3(l, b);
}

/* A dual-texture post matrix row: rows wrap within XF's 64-row bank at 0x500 */
static f32 post_row(u32 row, const f32 *w) { return row4(0x500u + (row & 63u) * 4u, w); }

/* Texture coordinate generator t into uv; pos the view-space position, nm the normal matrix */
static void texgen(const GxIn *in, const GxVtx *out, u32 t, u32 type, f32 *uv, const f32 *pos, u32 nm)
{
    u32 info = g_gx.xf[0x1040u + t], proj = info >> 1 & 1u, abc1 = info >> 2 & 1u, src = info >> 7 & 31u;
    u32 m = in->texmtx[t] * 4u;
    f32 v[4] = {0.0f, 0.0f, 1.0f, 1.0f}, s, tt, q = 1.0f;
    if (type == 1) {
        emboss(in, out, info, t, pos, nm, uv);
        return;
    }
    if (type == 2 || type == 3) { /* lit colour 0 or 1's red and green */
        uv[0] = out->col[type - 2][0] / 255.0f, uv[1] = out->col[type - 2][1] / 255.0f, uv[2] = 1.0f;
        return;
    }
    if (src == 0) memcpy(v, in->pos, 3 * sizeof(f32));
    else if (src == 1) memcpy(v, in->nrm, 3 * sizeof(f32));
    else if ((src == 3 || src == 4) && (in->has & 8u)) memcpy(v, in->nbt[src - 3], 3 * sizeof(f32)); /* binormal, tangent */
    else if (src == 2) v[0] = in->col[0][0] / 255.0f, v[1] = in->col[0][1] / 255.0f, v[2] = in->col[0][2] / 255.0f;
    else if (src >= 5 && src <= 12) v[0] = in->tex[src - 5][0], v[1] = in->tex[src - 5][1];
    if (!abc1) v[2] = 1.0f;
    s = row4(m, v), tt = row4(m + 4, v);
    if (proj) q = row4(m + 8, v);
    if (g_gx.xf[0x1012] & 1u) { /* dual texture: the post matrix (rows from 0x500) */
        u32 post = g_gx.xf[0x1050u + t], pm = post & 63u;
        f32 w[4] = {s, tt, q, 1.0f};
        if (post >> 8 & 1u) { /* normalise first */
            f32 len = sqrtf(s * s + tt * tt + q * q);
            if (len > 0.0f) w[0] /= len, w[1] /= len, w[2] /= len;
        }
        s = post_row(pm, w), tt = post_row(pm + 1u, w), q = post_row(pm + 2u, w);
    }
    if (q == 0.0f) {
        s = fminf(1.0f, fmaxf(-1.0f, s * 0.5f));
        tt = fminf(1.0f, fmaxf(-1.0f, tt * 0.5f));
    }
    uv[0] = s, uv[1] = tt, uv[2] = q;
}

void gx_xf_vertex(const GxIn *in, GxVtx *o)
{
    u32 m = in->pnmtx * 4u, ntex = g_gx.xf[0x103F] & 15u, nm = 0x400u + (in->pnmtx & 31u) * 3u;
    u32 nchan = g_gx.xf[0x1009] & 3u;
    f32 p[4] = {in->pos[0], in->pos[1], in->pos[2], 1.0f}, v[3], n[3] = {0}, k[6];
    for (int r = 0; r < 3; r++) v[r] = row4(m + 4u * (u32)r, p);
    memcpy(k, g_gx.xf + 0x1020u, sizeof k);
    if (g_gx.xf[0x1026] == 0) { /* perspective */
        o->pos[0] = k[0] * v[0] + k[1] * v[2], o->pos[1] = k[2] * v[1] + k[3] * v[2];
        o->pos[2] = k[4] * v[2] + k[5], o->pos[3] = -v[2];
    } else {
        o->pos[0] = k[0] * v[0] + k[1], o->pos[1] = k[2] * v[1] + k[3], o->pos[2] = k[4] * v[2] + k[5], o->pos[3] = 1.0f;
    }
    o->pos[2] += o->pos[3];
    /* Only a lit channel consumes the transformed normal. Texgen takes the original. */
    if ((g_gx.xf[0x100E] | g_gx.xf[0x100F] | g_gx.xf[0x1010] | g_gx.xf[0x1011]) & 2u) {
        for (int r = 0; r < 3; r++) n[r] = row3(nm + 3u * (u32)r, in->nrm);
        f32 len = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (len > 0.0f) n[0] /= len, n[1] /= len, n[2] /= len;
    }
    for (u32 c = 0; c < nchan && c < 2; c++) channel(in, c, v, n, o->col[c]);
    /* TEV projects all eight channels and reads t7.z for sprite bounds.
     * Texgen fully writes each active channel, including emboss above. */
    if (ntex > 8u) ntex = 8u;
    if (ntex < 8u) memset(o->uv + ntex, 0, (8u - ntex) * sizeof o->uv[0]);
    for (u32 t = 0; t < ntex; t++) {
        u32 type = g_gx.xf[0x1040u + t] >> 4 & 7u;
        if ((type == 2u || type == 3u) && type - 2u >= nchan) channel(in, type - 2u, v, n, o->col[type - 2u]);
        texgen(in, o, t, type, o->uv[t], v, nm);
    }
    for (u32 c = nchan; c < 2; c++) memset(o->col[c], 0, sizeof o->col[c]);
}

/* Flipper rasterizes screen positions in 12.4 fixed point: a projected vertex is moved onto that 1/16 pixel
 * grid. Two meshes that meet then share one edge; with float positions Skies' cloud backdrop halves (built from
 * different matrices) met 1/500 pixel apart across column 320's pixel centres, the top-left rule gave that column to
 * neither and the background showed through as a dark line. */
void gx_xf_snap(GxVtx *v, f32 x0, f32 y0, f32 width, f32 height)
{
    f32 w = v->pos[3], hw = width * 0.5f, hh = height * 0.5f, x, y;
    /* D3D clips after submission. A shared edge can cross the eye plane:
     * leaving its negative-W endpoint unsnapped makes the two clipped
     * intersections disagree even when both visible endpoints coincide. */
    if (w == 0.0f || !(hw > 0.0f) || !(hh > 0.0f)) return;
    x = x0 + (v->pos[0] / w + 1.0f) * hw, y = y0 + (1.0f - v->pos[1] / w) * hh;
    if (!(fabsf(x) < 8192.0f) || !(fabsf(y) < 8192.0f)) return; /* off the grid's range: left to clipping */
    x = floorf(x * 16.0f + 0.5f) * 0.0625f, y = floorf(y * 16.0f + 0.5f) * 0.0625f;
    v->pos[0] = ((x - x0) / hw - 1.0f) * w, v->pos[1] = (1.0f - (y - y0) / hh) * w;
}

/* All vertices must miss the same homogeneous clip plane. This works
 * across the eye plane, and only when the scissor excludes the viewport
 * guard band. Use the final snapped coordinates, including viewport flips.
 * With a display picture they must miss its plane too, two pixels further out:
 * Hor+ shows more on the left and right, and its scissor is rounded. */
int gx_outside(const GxVtx *vertices, u32 count, const D3D11_VIEWPORT *vp, const D3D11_RECT *sc)
{
    if ((f32)sc->left < vp->TopLeftX || (f32)sc->right > vp->TopLeftX + vp->Width ||
        (f32)sc->top < vp->TopLeftY || (f32)sc->bottom > vp->TopLeftY + vp->Height) return 0;
    unsigned mask = 63;
    for (u32 i = 0; i < count && mask; ++i) {
        const f32 *p = vertices[i].pos;
        mask &= (p[0] < -p[3]) | (p[0] > p[3]) << 1 | (p[1] < -p[3]) << 2 |
                (p[1] > p[3]) << 3 | (p[2] < 0) << 4 | (p[2] > p[3]) << 5;
    }
    if (!mask || !gx_display_rt) return mask != 0;
    f32 scale = 1, shift = 0, slack = 4.0f, mx = 1 + slack / vp->Width, my = 1 + slack / vp->Height;
    if (gx_proj_hook && g_gfx.wide_k > 1 && !g_gx.xf[0x1026]) { /* gx_xf_display with gx_hor_plus */
        scale = 1 / g_gfx.wide_k;
        shift = -gx_xf_f(0x1021) * (1 - scale);
        if (gx_xf_f(0x101A) < 0) shift = -shift;
    }
    for (u32 i = 0; i < count && mask; ++i) {
        const f32 *p = vertices[i].pos;
        f32 x = p[0] * scale + p[3] * shift, w = p[3] * mx, h = p[3] * my;
        mask &= (x < -w) | (x > w) << 1 | (p[1] < -h) << 2 | (p[1] > h) << 3 | 48u;
    }
    return mask != 0;
}

#include "gc_gx_xf_sprites.h"

/* A linear filter on a magnified sprite can reach across a repeat seam
 * or into the adjacent atlas cell. Carry the cell limits in unused
 * texgens so that only edge samples clamp, with the interior and its
 * mip derivatives unchanged. These are expanded display triangles. */
static void sprite_bounds(GxVtx *v, u32 n)
{
    if (n != 6 || !sprite_state()) return;
    /* Perspective HUD strips also require a screen-aligned rectangle. */
    if (!g_gx.xf[0x1026]) {
        for (u32 a = 0; a < 2; ++a) {
            f32 edge = v[0].pos[a];
            for (u32 i = 1; i < n; ++i) if (v[i].pos[a] != v[0].pos[a]) {
                if (edge != v[0].pos[a] && edge != v[i].pos[a]) return;
                edge = v[i].pos[a];
            }
        }
    }
    u32 image = g_gx.bp[0x88];
    f32 size[2] = {(f32)((image & 1023u) + 1), (f32)(((image >> 10) & 1023u) + 1)};
    for (u32 i = 0; i < n; ++i)
        if (v[i].pos[2] != v[0].pos[2] || v[i].pos[3] != v[0].pos[3] || v[i].uv[0][2] != 1) return;
    f32 low[2], high[2];
    for (u32 a = 0; a < 2; ++a) {
        f32 lo = v[0].uv[0][a], hi = lo;
        for (u32 i = 1; i < n; ++i) {
            f32 t = v[i].uv[0][a];
            if (t < lo) lo = t;
            if (t > hi) hi = t;
        }
        if (!(lo >= 0 && hi <= 1 && hi > lo)) return;
        for (u32 i = 0; i < n; ++i)
            if (v[i].uv[0][a] != lo && v[i].uv[0][a] != hi) return;
        u32 su = (g_gx.bp[0x30 + a] & 65535u) + 1;
        if (su != 1 && (f32)su != size[a]) return;
        low[a] = (floorf(lo * size[a]) + .5f) / size[a];
        high[a] = (ceilf(hi * size[a]) - .5f) / size[a];
        if (low[a] > high[a]) return;
    }
    /* SA2B's TOTAL cell includes the adjacent glyph's outline in
     * column 102 below the T crossbar. Only the lower part needs
     * one more texel of left padding. Keep the crossbar intact. */
    int total = image == 0x53fcff && low[0] == 102.5f / 256 && low[1] == 19.5f / 256 &&
                high[0] == 190.5f / 256 && high[1] == 35.5f / 256 && !strcmp(gc_game_id, "GSBJ8P");
    for (u32 i = 0; i < n; ++i) {
        memcpy(v[i].uv[6], low, sizeof low);
        v[i].uv[6][2] = total ? 25.5f / 256 : 0;
        memcpy(v[i].uv[7], high, sizeof high);
        v[i].uv[7][2] = 1;
    }
}

/* Shared post-snap transform. Perspective W=-Z, ortho W=1. */
int gx_xf_projection(f32 *scale, f32 *shift)
{
    f32 k[6], display[6];
    u32 ortho = g_gx.xf[0x1026];
    if (!gx_proj_hook || gx_display_span || (ortho && gx_proj_hook == gx_hor_plus) || g_gfx.wide_k <= 1) return 0;
    memcpy(k, g_gx.xf + 0x1020, sizeof k);
    memcpy(display, k, sizeof k);
    gx_proj_hook(k, ortho, display);
    if (k[0] == 0) return 0;
    *scale = display[0] / k[0];
    *shift = (display[1] - *scale * k[1]) * (ortho ? 1.0f : -1.0f);
    if (gx_xf_f(0x101a) < 0) *shift = -*shift;
    return 1;
}

void gx_xf_display(GxVtx *out, const GxVtx *in, u32 n)
{
    f32 scale, shift;
    if (out != in) memcpy(out, in, n * sizeof *out);
    if (gx_scene_edit) gx_scene_edit(out, n);
    if (n == 6) sprite_bounds(out, n);
    else if (n) sprite_row(out, n);
    if (!gx_xf_projection(&scale, &shift)) return;
    for (u32 i = 0; i < n; i++) out[i].pos[0] = out[i].pos[0] * scale + out[i].pos[3] * shift;
}
