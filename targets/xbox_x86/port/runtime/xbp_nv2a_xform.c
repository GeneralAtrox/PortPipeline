/* The QA snapshot's vertex side: the bound vertex program and its 192 constants (c[-38] and c[-37] set from the
 * viewport, as SetViewport does), or the fixed-function matrices, lights and texture generation; and the attribute
 * layout each draw reads (XbqVertex). XYZRHW vertices take a nine-instruction pass-through program. Matrices are sent
 * as NV2A constant rows (the D3D matrix's columns); the inverse model-view goes untransposed, for normals.
 * Nearest existing: xbp_d3d_draw.c's fvf_layout and xbp_d3d_vsh.c's interpreter read the same layouts and code. */
#include <math.h>
#include <string.h>
#include "xbp_nv097.h"
#include "xbp_display.h"

#define SIMPLE(m) g_xd.simple[((m) - 0x300u) / 4u]
enum { XF_FIXED = 0x4u, XF_PROGRAM = 0x6u, PASS_CONST = 191u, PASS_N = 9u }; /* execution mode: range PRIV */
static u32 s_code[INSN_MAX][4], s_code_n = ~0u;
static f32x s_vc[192][4];
static u8 s_vc_known[192];

void xbq_vertex_reset(void)
{
    s_code_n = ~0u;
    memset(s_vc_known, 0, sizeof s_vc_known);
}

static void mul(const f32x *a, const f32x *b, f32x *o)
{
    for (u32 r = 0; r < 4u; r++)
        for (u32 c = 0; c < 4u; c++) o[r * 4u + c] = a[r * 4u] * b[c] + a[r * 4u + 1u] * b[4u + c] +
                                                    a[r * 4u + 2u] * b[8u + c] + a[r * 4u + 3u] * b[12u + c];
}

/* Fixed matrices and programmable constants alias the same XF rows. Cache
 * by row in both directions, bypassing the independent method shadows. */
static void xf_row(u32 i, u32 method, const f32x *v)
{
    if (s_vc_known[i] && !memcmp(s_vc[i], v, 16u)) return;
    if (method == NV_TRANSFORM_CONSTANT) xbq_method(NV_TRANSFORM_CONSTANT_LOAD, i);
    for (u32 k = 0; k < 4u; k++) {
        u32 bits;
        memcpy(&bits, &v[k], 4);
        xbq_method(method + 4u * k, bits);
    }
    memcpy(s_vc[i], v, 16u), s_vc_known[i] = 1;
}

static void matrix(u32 method, u32 first, const f32x *m, int transpose)
{
    for (u32 r = 0; r < 4u; r++) {
        f32x row[4];
        for (u32 c = 0; c < 4u; c++) row[c] = transpose ? m[c * 4u + r] : m[r * 4u + c];
        xf_row(first + r, method + 16u * r, row);
    }
}

static int inverse(const f32x *m, f32x *o)
{
    f32x a[16];
    memcpy(a, m, sizeof a), memset(o, 0, 16u * sizeof *o);
    o[0] = o[5] = o[10] = o[15] = 1.0f;
    for (u32 c = 0; c < 4u; c++) {
        u32 p = c;
        for (u32 r = c + 1u; r < 4u; r++)
            if (fabsf(a[r * 4u + c]) > fabsf(a[p * 4u + c])) p = r;
        if (a[p * 4u + c] == 0) return 0;
        for (u32 k = 0; k < 4u; k++) {
            f32x t = a[c * 4u + k];
            a[c * 4u + k] = a[p * 4u + k], a[p * 4u + k] = t;
            t = o[c * 4u + k], o[c * 4u + k] = o[p * 4u + k], o[p * 4u + k] = t;
        }
        f32x pivot = a[c * 4u + c];
        for (u32 k = 0; k < 4u; k++) a[c * 4u + k] /= pivot, o[c * 4u + k] /= pivot;
        for (u32 r = 0; r < 4u; r++) {
            f32x f = a[r * 4u + c];
            if (r == c || f == 0) continue;
            for (u32 k = 0; k < 4u; k++) a[r * 4u + k] -= f * a[c * 4u + k], o[r * 4u + k] -= f * o[c * 4u + k];
        }
    }
    return 1;
}

static void load(const u32 (*code)[4], u32 n)
{
    int writes = 0;
    for (u32 i = 0; i < n; i++) writes |= ((code[i][3] >> 12) & 15u) && !((code[i][3] >> 11) & 1u);
    xbq_state(NV_TRANSFORM_PROGRAM_CXT_WRITE_EN, (u32)writes);
    if (n != s_code_n || memcmp(code, s_code, n * 16u)) {
        xbq_method(NV_TRANSFORM_PROGRAM_LOAD, 0);
        for (u32 i = 0; i < n * 4u; i++) xbq_method(NV_TRANSFORM_PROGRAM + 4u * (i & 31u), code[i / 4u][i % 4u]);
        memcpy(s_code, code, n * 16u), s_code_n = n;
    }
    xbq_state(NV_TRANSFORM_EXECUTION_MODE, XF_PROGRAM);
    xbq_method(NV_TRANSFORM_PROGRAM_START, 0);
    if (writes) memset(s_vc_known, 0, sizeof s_vc_known);
}

/* Xemu truncates screen coordinates to sixteenths. Round to nearest, and
 * match the native viewport's half-pixel shift only for integer centers. */
static f32x pixel_offset(void) { return xbp_display.integer_centers ? 0.53125f : 0.03125f; }

/* scale (c[-38]) and offset (c[-37]) of the D3D viewport in screen pixels and depth-buffer units */
static void viewport(f32x *scale, f32x *offset)
{
    const f32x *vp = g_xd.vp, zs = xbq_zscale();
    scale[0] = vp[2] * 0.5f, scale[1] = -vp[3] * 0.5f, scale[2] = zs * (vp[5] - vp[4]), scale[3] = 0;
    offset[0] = vp[0] + vp[2] * 0.5f + pixel_offset(), offset[1] = vp[1] + vp[3] * 0.5f + pixel_offset();
    offset[2] = zs * vp[4], offset[3] = 0;
}

/* One instruction as xbp_d3d_vsh.c decodes it: MAC (MOV 1, MUL 2) of v[in] (by c[PASS_CONST]) or ILU (RCP 2) */
static void insn(u32 *w, u32 mac, u32 ilu, u32 in, u32 swizzle, u32 out, u32 mask)
{
    memset(w, 0, 16u);
    w[1] = mac << 21 | ilu << 25 | PASS_CONST << 13 | in << 9 | (mac ? swizzle : 0);
    if (mac) w[2] |= 2u << 26;               /* A: v */
    if (mac == 2u) w[2] |= 0x1Bu << 17 | 3u << 11; /* B: c */
    if (ilu) w[2] |= swizzle << 2, w[3] |= 2u << 28; /* C: v */
    else w[3] |= 1u << 28; /* C: R0. NV2A decoders read the selector even when MOV/MUL ignore C. */
    w[3] |= mask << 12 | 1u << 11 | out << 3 | (ilu ? 1u << 2 : 0);
}

/* screen-space vertices: oPos = (x, y, z * zscale) / rhw, w = 1 / rhw; colours and coordinates pass through */
static void passthrough(void)
{
    static const u8 outs[PASS_N - 2u][3] = {{3, 3, 15}, {4, 4, 15}, {4, 5, 8}, {9, 9, 15}, {10, 10, 15}, {11, 11, 15},
                                            {12, 12, 15}};
    u32 code[PASS_N][4];
    f32x k[4] = {1.0f, 1.0f, xbq_zscale(), 1.0f};
    insn(code[0], 2u, 0, 0, 0x1Bu, 0, 0xEu);
    insn(code[1], 0, 2u, 0, 0xFFu, 0, 1u);
    for (u32 i = 0; i < PASS_N - 2u; i++)
        insn(code[2u + i], 1u, 0, outs[i][0], i == 2u ? 0xFFu : 0x1Bu, outs[i][1], outs[i][2]);
    code[PASS_N - 1u][3] |= 1u;
    xf_row(PASS_CONST, NV_TRANSFORM_CONSTANT, k);
    load((const u32 (*)[4])code, PASS_N);
}

static void colors(u32 method, const f32x *light, const f32x *material, int use_material)
{
    for (u32 k = 0; k < 3u; k++) xbq_statef(method + 4u * k, light[k] * (use_material ? material[k] : 1.0f));
}

static void lights(const XbqVertex *v)
{
    static const f32x black[3] = {0};
    int normal = v->stream[2] < 16u;
    const f32x *view = g_xd.xf[0];
    const XbpMaterial *m = &g_xd.material;
    u32 mask = 0, slot = 0, vertex = g_xd.color_vertex != 0;
    u32 src[3] = {g_xd.emissive_source, g_xd.ambient_source, g_xd.diffuse_source};
    xbq_state(NV_LIGHTING_ENABLE, g_xd.lighting == 1u);
    if (g_xd.lighting != 1u) return;
    for (u32 k = 0; k < 3u; k++)
        if (!vertex || src[k] > 2u || (src[k] && v->stream[2u + src[k]] >= 16u)) src[k] = 0;
    /* NV097 computes ambientSource * MATERIAL_EMISSION + emissionSource.
     * Both constant sources read SCENE_AMBIENT_COLOR, so fold constant
     * terms together and keep the multiplier for vertex-sourced ambient. */
    for (u32 k = 0; k < 3u; k++) {
        f32x amb = (f32x)((g_xd.ambient >> (16u - 8u * k)) & 255u) / 255.0f;
        f32x scene = src[1] ? 0.0f : amb * m->ambient[k];
        if (!src[0]) scene += m->emissive[k];
        xbq_statef(NV_SCENE_AMBIENT_COLOR + k * 4u, scene);
        xbq_statef(NV_MATERIAL_EMISSION + k * 4u, src[1] ? amb : src[0] ? 1.0f : 0.0f);
    }
    xbq_statef(NV_MATERIAL_ALPHA, m->diffuse[3]);
    xbq_state(NV_COLOR_MATERIAL, (src[0] & 3u) | (src[1] & 3u) << 2 | (src[2] & 3u) << 4);
    xbq_state(NV_LIGHT_CONTROL, 1u);
    for (u32 i = 0; i < 64u && slot < 8u; i++) {
        const XbpLight *l = xbp_light(i);
        f32x p[3], d[3], len;
        if (!((i < 32u ? g_xd.lights_on >> i : g_xd.lights_high >> (i - 32u)) & 1u)) continue;
        for (u32 k = 0; k < 3u; k++) {
            p[k] = l->position[0] * view[k] + l->position[1] * view[4u + k] + l->position[2] * view[8u + k] +
                   view[12u + k];
            d[k] = -(l->direction[0] * view[k] + l->direction[1] * view[4u + k] + l->direction[2] * view[8u + k]);
        }
        len = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
        colors(NV_LIGHT(NV_LIGHT_AMBIENT, slot), l->ambient, m->ambient, !src[1]);
        /* Without a normal the native path keeps only ambient and emission. */
        colors(NV_LIGHT(NV_LIGHT_DIFFUSE, slot), normal ? l->diffuse : black, m->diffuse, !src[2]);
        colors(NV_LIGHT(NV_LIGHT_SPECULAR, slot), normal ? l->specular : black, m->specular, 1);
        if (l->type == 3u) {
            f32x h[3] = {d[0], d[1], d[2] - 1.0f}, hl = h[0] * h[0] + h[1] * h[1] + h[2] * h[2];
            for (u32 k = 0; k < 3u; k++) {
                xbq_statef(NV_LIGHT(NV_LIGHT_INFINITE_DIRECTION, slot) + 4u * k, len > 0 ? d[k] / sqrtf(len) : 0);
                xbq_statef(NV_LIGHT(NV_LIGHT_INFINITE_HALF, slot) + 4u * k, hl > 0 ? h[k] / sqrtf(hl) : 0);
            }
        } else {
            xbq_statef(NV_LIGHT(NV_LIGHT_LOCAL_RANGE, slot), l->range);
            for (u32 k = 0; k < 3u; k++) {
                xbq_statef(NV_LIGHT(NV_LIGHT_LOCAL_POSITION, slot) + 4u * k, p[k]);
                xbq_statef(NV_LIGHT(NV_LIGHT_LOCAL_ATTENUATION, slot) + 4u * k, l->attenuation[k]);
            }
        }
        mask |= (l->type == 3u ? 1u : 2u) << (2u * slot++); /* infinite, or local (spot cones are not lowered) */
    }
    xbq_state(NV_LIGHT_ENABLE_MASK, mask);
}

/* World, view and projection with the viewport folded in, as the XDK's composite matrix */
static void fixed(const XbqVertex *v)
{
    f32x wv[16], vp[16] = {0}, pv[16], all[16], inv[16], scale[4], offset[4];
    static const u32 gen[4] = {0, 0x8511u, 0x2400u, 0x8512u}; /* off, NORMAL_MAP, EYE_LINEAR, REFLECTION_MAP */
    viewport(scale, offset);
    vp[0] = scale[0], vp[5] = scale[1], vp[10] = scale[2], vp[15] = 1.0f;
    vp[12] = offset[0] - pixel_offset(), vp[13] = offset[1] - pixel_offset(), vp[14] = offset[2];
    mul(g_xd.xf[6], g_xd.xf[0], wv), mul(g_xd.xf[1], vp, pv), mul(wv, pv, all);
    xbq_state(NV_TRANSFORM_EXECUTION_MODE, XF_FIXED);
    xbq_state(NV_SKIN_MODE, 0);
    matrix(NV_MODEL_VIEW_MATRIX, 8u, wv, 1);
    if (inverse(wv, inv)) matrix(NV_INVERSE_MODEL_VIEW_MATRIX, 12u, inv, 0);
    matrix(NV_PROJECTION_MATRIX, 4u, pv, 1);
    matrix(NV_COMPOSITE_MATRIX, 0u, all, 1);
    offset[0] = offset[1] = pixel_offset(), offset[2] = 0;
    xf_row(59u, NV_VIEWPORT_OFFSET, offset);
    xf_row(58u, NV_VIEWPORT_SCALE, scale);
    for (u32 s = 0; s < 4u; s++) {
        u32 tci = (g_xd.tss[s][XBP_TSS_TEXCOORD] >> 16) & 3u, on = g_xd.tss[s][21] != 0;
        for (u32 c = 0; c < 4u; c++) xbq_state(NV_TEXGEN_S + 16u * s + 4u * c, c < 3u ? gen[tci] : 0);
        xbq_state(NV_TEXTURE_MATRIX_ENABLE + 4u * s, on);
        if (on) matrix(NV_TEXTURE_MATRIX + 64u * s, 0x44u + 8u * s, g_xd.xf[2u + s], 1);
    }
    lights(v);
}

static void attr(XbqVertex *v, u32 a, u32 fmt, u32 offset)
{
    v->fmt[a] = fmt, v->stream[a] = 0, v->offset[a] = offset;
}

/* D3DFVF: position (XYZ, XYZRHW, XYZB1-4), normal, point size, diffuse, specular, texture sets by TEXCOORDINDEX */
static int fvf(u32 f, u32 stride, XbqVertex *v, int *pre)
{
    static const u32 sizes[4] = {2u, 3u, 4u, 1u};
    u32 pos = f & 0x00Eu, tc = (f >> 8) & 15u, off, at[4], n[4];
    if (tc > 4u) return 0;
    *pre = pos == 0x004u;
    if (pos == 0x004u) attr(v, 0, 0x42u, 0), off = 16u;
    else if (pos == 0x002u) attr(v, 0, 0x32u, 0), off = 12u;
    else if (pos >= 0x006u && pos <= 0x00Cu) {
        u32 weights = (pos - 0x004u) / 2u;
        attr(v, 0, 0x32u, 0), attr(v, 1u, 0x02u | weights << 4, 12u), off = 12u + 4u * weights;
    } else return 0;
    if (f & 0x010u) attr(v, 2u, 0x32u, off), off += 12u;
    if (f & 0x020u) attr(v, 6u, 0x12u, off), off += 4u;
    if (f & 0x040u) attr(v, 3u, 0x40u, off), off += 4u;
    if (f & 0x080u) attr(v, 4u, 0x40u, off), off += 4u;
    for (u32 i = 0; i < tc; i++) at[i] = off, n[i] = sizes[(f >> (16u + 2u * i)) & 3u], off += 4u * n[i];
    for (u32 s = 0; s < 4u; s++) {
        u32 k = g_xd.tss[s][XBP_TSS_TEXCOORD] & 0xFFFFu;
        if (k < tc) attr(v, 9u + s, 0x02u | n[k] << 4, at[k]);
    }
    for (u32 a = 0; a < 16u; a++) v->stride[a] = stride ? stride : off;
    return 1;
}

int xbq_vertex(XbqVertex *v, u32 up_stride)
{
    u32 h = g_xd.vshader;
    int pre = 0;
    memset(v, 0, sizeof *v);
    for (u32 a = 0; a < 16u; a++) v->fmt[a] = 0x02u, v->stream[a] = ~0u;
    if (h & 1u) {
        const XbpVsh *p = xbp_vsh_known(h) ? g_xbp_vsh[(h - XBP_VSH_HANDLE0) / 2u] : NULL;
        f32x scale[4], offset[4];
        if (!p || p->n > INSN_MAX) return g_xbq_skip.program++, 0;
        for (u32 a = 0; a < 16u; a++) {
            /* Declaration-only handles use fixed_vertex's per-stage texture coordinate routing. */
            u32 src = !p->n && a >= 9u && a < 13u ? 9u + (g_xd.tss[a - 9u][XBP_TSS_TEXCOORD] & 3u) : a;
            const XbpVshIn *in = &p->in[src];
            if (!in->used || (up_stride && in->stream)) continue;
            v->fmt[a] = in->type, v->stream[a] = in->stream, v->offset[a] = in->offset;
            v->stride[a] = up_stride ? up_stride : g_xd.stride[in->stream & 15u];
        }
        if (!p->n) {
            fixed(v);
            return 1;
        }
        int reserved = !(g_xd.constant_mode & 0x10u);
        viewport(scale, offset);
        for (u32 i = 0; i < 192u; i++) {
            if (reserved && i == 58u) xf_row(i, NV_VIEWPORT_SCALE, scale);
            else if (reserved && i == 59u) xf_row(i, NV_VIEWPORT_OFFSET, offset);
            else xf_row(i, NV_TRANSFORM_CONSTANT, g_xbp_vc[i]);
        }
        xbq_state(NV_LIGHTING_ENABLE, 0);
        load((const u32 (*)[4])p->code, p->n);
        return 1;
    }
    if (!fvf(h, up_stride ? up_stride : g_xd.stride[0], v, &pre)) return g_xbq_skip.layout++, 0;
    if (pre) {
        xbq_state(NV_LIGHTING_ENABLE, 0);
        passthrough();
    } else fixed(v);
    return 1;
}
