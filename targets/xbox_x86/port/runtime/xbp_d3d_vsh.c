/* NV2A vertex shaders consume declared attributes from the title's streams.
 * The interpreter runs paired MAC and ILU operations. The XDK's viewport
 * instructions use c[-38] and c[-37]; for programs using those reserved
 * constants, the host applies the viewport after interpreting the program. */
#include <windows.h>
#include <emmintrin.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "xbp_d3d.h"
#include "base.h"
#include "frame_capture.h"
#include "xbp_display.h"
#include "xbp_d3d_vsh_index.h"
#include "xbp_d3d_lighting.h"

#define HANDLE0 XBP_VSH_HANDLE0
#define F(w, bit, n) ((ins[w] >> (bit)) & ((1u << (n)) - 1u))

XbpVsh *g_xbp_vsh[VSH_MAX]; /* xbp_d3d.h: the GPU pack writes them, the replay restores them */
u32 g_xbp_nvsh;
f32x g_xbp_vc[192][4];
static XbpHv *s_out;
static u32 s_out_cap;

static XbpVsh *find(u32 h)
{
    u32 i = (h - HANDLE0) / 2u;
    return (h & 1u) && h >= HANDLE0 && i < g_xbp_nvsh ? g_xbp_vsh[i] : NULL;
}

int xbp_vsh_known(u32 h) { return find(h) != NULL; }

u32 xbp_vsh_type_bytes(u32 t)
{
    u32 fmt = t & 0xFu, n = t >> 4;
    if (t == 0x72u) return 12u;
    return fmt == 2u ? 4u * n : fmt == 0u || fmt == 6u ? 4u : fmt == 5u || fmt == 1u ? 2u * n : fmt == 4u ? n : 0;
}

static void parse_decl(XbpVsh *s, u32 d)
{
    u32 stream = 0, off = 0;
    for (u32 k = 0; d && k < 256u; k++) {
        u32 t = rd32(d + 4u * k), kind = t >> 29;
        if (t == 0xFFFFFFFFu) break;
        if (kind == 1u) stream = t & 0xFu, off = 0;
        else if (kind == 2u && (t & 0x10000000u)) off += (t & 0x08000000u) ? (t >> 16) & 0xFFu : 4u * ((t >> 16) & 0xFu);
        else if (kind == 2u) {
            XbpVshIn *in = &s->in[t & 0xFu];
            in->used = 1, in->stream = stream, in->offset = off, in->type = (t >> 16) & 0xFFu;
            off += xbp_vsh_type_bytes(in->type);
        } else if (kind == 4u) k += 4u * ((t >> 25) & 0xFu);
        else if (kind == 5u) k += (t >> 24) & 0xFu;
    }
}

/* D3DDevice_CreateVertexShader(pDeclaration, pFunction, pHandle, Usage) */
static int h_create(XbCpu *c, u32 *r)
{
    XbpVsh *s = g_xbp_nvsh < VSH_MAX ? (XbpVsh *)calloc(1, sizeof *s) : NULL;
    u32 fn = D3A(1);
    *r = 0;
    if (!s) return wr32(D3A(2), 0), *r = 0x8007000Eu, 1;
    parse_decl(s, D3A(0));
    if (fn && (rd32(fn) & 0xFFFFu) == 0x2078u) {
        s->n = rd32(fn) >> 16;
        if (s->n > INSN_MAX) s->n = INSN_MAX;
        for (u32 i = 0; i < s->n; i++)
            for (u32 w = 0; w < 4u; w++) s->code[i][w] = rd32(fn + 4u + 16u * i + 4u * w);
        for (u32 i = 0; i < s->n; i++) {
            const u32 *ins = s->code[i];
            u32 cx = F(1, 13, 8), uses_c = F(2, 26, 2) == 3u || F(2, 11, 2) == 3u || F(3, 28, 2) == 3u;
            s->std |= uses_c && (cx == 58u || cx == 59u);
        }
    }
    g_xbp_vsh[g_xbp_nvsh] = s;
    wr32(D3A(2), HANDLE0 + 2u * g_xbp_nvsh++);
    return 1;
}

void xbp_vsh_fetch(u32 type, const u8 *p, f32x *o)
{
    u32 fmt = type & 0xFu, n = type >> 4;
    o[0] = o[1] = o[2] = 0, o[3] = 1;
    if (type == 0x72u) memcpy(o, p, 8), memcpy(&o[3], p + 8, 4);
    else if (fmt == 2u) memcpy(o, p, 4u * (n > 4u ? 4u : n));
    else if (fmt == 0u) o[0] = p[2] / 255.0f, o[1] = p[1] / 255.0f, o[2] = p[0] / 255.0f, o[3] = p[3] / 255.0f;
    else if (fmt == 5u || fmt == 1u)
        for (u32 k = 0; k < n && k < 4u; k++) {
            s16 v;
            memcpy(&v, p + 2u * k, 2);
            o[k] = fmt == 5u ? (f32x)v : (f32x)v / 32767.0f;
        }
    else if (fmt == 4u)
        for (u32 k = 0; k < n && k < 4u; k++) o[k] = p[k] / 255.0f;
    else if (fmt == 6u) {
        u32 v;
        memcpy(&v, p, 4);
        o[0] = (f32x)((s32)(v << 21) >> 21) / 1023.0f, o[1] = (f32x)((s32)(v << 10) >> 21) / 1023.0f;
        o[2] = (f32x)((s32)v >> 22) / 511.0f;
    }
}

static __forceinline s32 vp_constant_index(const u32 *ins, s32 a0)
{
    s32 ci = (s32)F(1, 13, 8) + (F(3, 1, 1) ? a0 : 0);
    return ci;
}

/* XbpVshIn a (0), b (1) or c (2) of an instruction: a temporary, the vertex register or a constant, swizzled, negated */
static __forceinline void src(const u32 *ins, u32 which, f32x r[16][4], f32x v[16][4], s32 a0, int viewport, f32x *o)
{
    static const f32x zero[4] = {0, 0, 0, 0};
    static const f32x one[4] = {1, 1, 1, 1};
    u32 neg, sw, reg, mux;
    const f32x *s;
    if (which == 0) neg = F(1, 8, 1), sw = F(1, 0, 8), reg = F(2, 28, 4), mux = F(2, 26, 2);
    else if (which == 1u) neg = F(2, 25, 1), sw = F(2, 17, 8), reg = F(2, 13, 4), mux = F(2, 11, 2);
    else neg = F(2, 10, 1), sw = F(2, 2, 8), reg = F(2, 0, 2) << 2 | F(3, 30, 2), mux = F(3, 28, 2);
    if (mux == 1u) s = r[reg];
    else if (mux == 2u) s = v[F(1, 9, 4)];
    else if (mux == 3u) {
        s32 ci = vp_constant_index(ins, a0);
        if (viewport && (ci == 58 || ci == 59)) s = ci == 58 ? one : zero;
        else s = ci >= 0 && ci < 192 ? g_xbp_vc[ci] : zero;
    } else s = zero;
    if (sw == 0x1bu || sw == 0 || sw == 0x55u || sw == 0xaau || sw == 0xffu) {
        __m128 value = sw == 0x1bu ? _mm_loadu_ps(s) : _mm_set1_ps(s[sw & 3u]);
        if (neg) value = _mm_xor_ps(value, _mm_set1_ps(-0.0f));
        _mm_storeu_ps(o, value);
        return;
    }
    for (u32 k = 0; k < 4u; k++) {
        f32x x = s[(sw >> (6u - 2u * k)) & 3u];
        o[k] = neg ? -x : x;
    }
}

static __forceinline void put(f32x *d, const f32x *s, u32 mask)
{
    if (mask == 15u) { memcpy(d, s, 16); return; }
    for (u32 k = 0; k < 4u; k++)
        if (mask & (8u >> k)) d[k] = s[k];
}

/* Preserve the NV2A zero rule even for 0 * infinity. Keep dot products
 * in the original evaluation order and never contract MAD into an FMA. */
static __forceinline __m128 vp_mul(__m128 x, __m128 y)
{
    __m128 zero = _mm_setzero_ps();
    __m128 mask = _mm_or_ps(_mm_cmpeq_ps(x, zero), _mm_cmpeq_ps(y, zero));
    return _mm_andnot_ps(mask, _mm_mul_ps(x, y));
}

static __forceinline void mac(u32 op, const f32x *a, const f32x *b, const f32x *c, f32x *m, s32 *a0)
{
    __m128 x = _mm_loadu_ps(a), y, result;
    if (op == 1u) { _mm_storeu_ps(m, x); return; }
    if (op == 3u) { _mm_storeu_ps(m, _mm_add_ps(x, _mm_loadu_ps(c))); return; }
    if (op == 13u) { *a0 = (s32)floorf(a[0]); return; }
    if (op > 13u) return;
    y = _mm_loadu_ps(b);
    switch (op) {
    case 2: result = vp_mul(x, y); break;
    case 4: result = _mm_add_ps(vp_mul(x, y), _mm_loadu_ps(c)); break;
    case 5: case 6: case 7: {
        f32x d[4];
        _mm_storeu_ps(d, vp_mul(x, y));
        result = _mm_set1_ps(d[0] + d[1] + d[2] + (op == 7u ? d[3] : op == 6u ? b[3] : 0));
        break;
    }
    case 8:
        _mm_storeu_ps(m, vp_mul(x, y));
        m[0] = 1; m[2] = a[2]; m[3] = b[3];
        return;
    case 9: result = _mm_min_ps(x, y); break;
    case 10: result = _mm_max_ps(x, y); break;
    case 11: result = _mm_and_ps(_mm_cmplt_ps(x, y), _mm_set1_ps(1)); break;
    case 12: result = _mm_and_ps(_mm_cmpge_ps(x, y), _mm_set1_ps(1)); break;
    default: return;
    }
    _mm_storeu_ps(m, result);
}

static void ilu(u32 op, const f32x *c, f32x *l)
{
    f32x x = c[0], e;
    switch (op) {
    case 1: memcpy(l, c, 16); return;
    case 2: x = 1.0f / x; break;
    case 3:
        x = 1.0f / x;
        if (x > 0) x = x < 5.42101e-20f ? 5.42101e-20f : x > 1.884467e19f ? 1.884467e19f : x;
        else x = x > -5.42101e-20f ? -5.42101e-20f : x < -1.884467e19f ? -1.884467e19f : x;
        break;
    case 4: x = 1.0f / sqrtf(fabsf(x)); break;
    case 5: e = floorf(x), l[0] = powf(2.0f, e), l[1] = x - e, l[2] = powf(2.0f, x), l[3] = 1; return;
    case 6:
        x = fabsf(x), e = x > 0 ? floorf(log2f(x)) : -INFINITY;
        l[0] = e, l[1] = x > 0 ? x / powf(2.0f, e) : 0, l[2] = x > 0 ? log2f(x) : -INFINITY, l[3] = 1;
        return;
    case 7:
        l[0] = 1, l[1] = c[0] > 0 ? c[0] : 0, l[3] = 1;
        e = c[3] < -128.0f ? -128.0f : c[3] > 128.0f ? 128.0f : c[3];
        l[2] = c[0] > 0 ? powf(c[1] > 0 ? c[1] : 0, e) : 0;
        return;
    default: return;
    }
    l[0] = l[1] = l[2] = l[3] = x;
}
static void run(const XbpVsh *s, f32x v[16][4], f32x out[13][4], int viewport)
{
    f32x r[16][4], a[4], b[4], c[4], m[4], l[4];
    s32 a0 = 0;
    out[6][0] = xbp_point_size(v[0], NULL);
    memset(r, 0, sizeof r);
    for (u32 i = 0; i < s->n; i++) {
        const u32 *ins = s->code[i];
        u32 mo = F(1, 21, 4), io = F(1, 25, 3), mm = F(3, 24, 4), rr = F(3, 20, 4), im = F(3, 16, 4), om = F(3, 12, 4);
        /* Only ADD, MAD and the paired ILU read C. MOV, ADD and ARL ignore B. */
        if (mo) src(ins, 0, r, v, a0, viewport, a);
        if (mo >= 2u && mo != 3u && mo <= 12u) src(ins, 1, r, v, a0, viewport, b);
        if (io || mo == 3u || mo == 4u) src(ins, 2, r, v, a0, viewport, c);
        memset(m, 0, sizeof m), memset(l, 0, sizeof l);
        if (mo) mac(mo, a, b, c, m, &a0);
        if (io) ilu(io, c, l);
        if (mo && mo != 13u && mm) put(r[rr], m, mm);
        if (io && im) put(r[mo ? 1u : rr], l, im);
        if (om) {
            u32 at = F(3, 3, 8);
            const f32x *val = F(3, 2, 1) ? l : m;
            if (!F(3, 11, 1)) {
                if (at < 192u) put(g_xbp_vc[at], val, om);
            } else if (at < 13u) {
                put(out[at], val, om);
                if (at == 0) put(r[12], val, om); /* oPos and r12 are one register */
            }
        }
        if (F(3, 0, 1)) break;
    }
}
static u32 pack(const f32x *f)
{
    static const u32 shift[4] = {16u, 8u, 0u, 24u};
    u32 v = 0;
    for (u32 k = 0; k < 4u; k++) {
        f32x x = f[k] < 0 ? 0 : f[k] > 1 ? 1 : f[k];
        v |= (u32)(x * 255.0f + 0.5f) << shift[k];
    }
    return v;
}
static void place(f32x out[13][4], XbpHv *o, int programmed, int viewport)
{
    f32x *p = out[0], w = p[3];
    if (programmed && viewport) {
        if (w == 0) w = 1.0f;
        o->p[0] = p[0] * w, o->p[1] = p[1] * w, o->p[2] = p[2] * w, o->p[3] = w;
    } else if (programmed) {
        u32 bw, bh;
        xbp_target_size(&bw, &bh);
        if (w == 0) w = 1.0f;
        o->p[0] = (p[0] / (f32x)bw * 2.0f - 1.0f) * w, o->p[1] = (1.0f - p[1] / (f32x)bh * 2.0f) * w;
        o->p[2] = p[2] / 16777215.0f * w, o->p[3] = w;
    } else memcpy(o->p, p, sizeof o->p);
    const f32x *uv = out[9];
    o->c = pack(out[3]), o->uv[0] = uv[0], o->uv[1] = uv[1];
    for (u32 s = 0; s < 4u; s++) o->tex_z[s] = out[9u + s][2], o->tex_q[s] = out[9u + s][3];
    for (u32 s = 1; s < 4u; s++) memcpy(o->uv_extra[s - 1u], out[9u + s], sizeof o->uv_extra[0]);
    o->specular = pack(out[4]);
    o->fog = out[5][0];
    o->point_size = out[6][0];
}
void xbp_vsh_push_vertex(const XbpVsh *program, f32x v[16][4], const f32x *matrix, int composite, XbpHv *out)
{
    f32x outputs[13][4] = {{0}};
    outputs[3][0] = outputs[3][1] = outputs[3][2] = outputs[3][3] = 1.0f;
    outputs[10][3] = 1.0f;
    if (program) run(program, v, outputs, 0);
    else {
        f32x *position = outputs[0];
        for (u32 row = 0; row < 4u; row++) {
            u32 start = composite ? row * 4u : row, step = composite ? 1u : 4u;
            for (u32 col = 0; col < 4u; col++) position[row] += v[0][col] * matrix[start + col * step];
        }
        if (composite && position[3] != 0)
            for (u32 k = 0; k < 3u; k++) position[k] = position[k] / position[3] + g_xbp_vc[59][k];
        memcpy(outputs[3], v[3], sizeof outputs[3]);
        memcpy(outputs[4], v[4], sizeof outputs[4]);
        for (u32 s = 0; s < 4u; s++) memcpy(outputs[9u + s], v[9u + s], sizeof outputs[9]);
        outputs[6][0] = xbp_point_size(v[0], v[6][0] > 0 ? v[6] : NULL);
        outputs[5][0] = xbp_fog_coordinate(v[0], v[4][3], v[5][0]);
    }
    place(outputs, out, program || composite, 0);
}

#include "xbp_d3d_vsh_trace.h"
#include "xbp_d3d_vsh_batch.h"
#include "xbp_d3d_vsh_gv.h"

/* n vertices from `first` of the streams (or of `up`, stream 0's data, at up_stride), drawn as prim */
void xbp_vsh_draw(XbpIndices ix, u32 first, const u8 *up, u32 up_stride)
{
    const u16 *idx = ix.data;
    u32 prim = ix.prim, count = ix.count, n = ix.hi;
    const XbpVsh *s = find(g_xd.vshader);
    const u8 *base[16] = {0};
    u32 stride[16] = {0};
    u32 vertices; int viewport;
    f32x v[16][4], out[13][4], wvp[16];
    if (!s || !n || s->n > INSN_MAX || gv_draw(s, ix, first, up, up_stride)) return;
    vertices = idx ? remap_vertices(idx, count, n) : n;
    if (!vertices) return;
    if (vertices > s_out_cap) {
        free(s_out);
        s_out_cap = vertices + 1024u;
        if ((s_out = (XbpHv *)malloc(sizeof *s_out * s_out_cap)) == NULL) {
            s_out_cap = 0;
            return;
        }
    }
    for (u32 k = 0; k < 16u; k++) {
        u32 st = s->in[k].stream, vb = g_xd.stream[st];
        if (!s->in[k].used) continue;
        if (up) {
            stride[k] = up_stride;
            if (!st && s->in[k].offset + xbp_vsh_type_bytes(s->in[k].type) <= up_stride) base[k] = up;
        } else if (vb) {
            u64 offset, size;
            stride[k] = g_xd.stride[st];
            offset = (rd32(vb + 4u) & XBP_RAM_MASK) + (u64)first * stride[k];
            size = (u64)(n - 1u) * stride[k] + s->in[k].offset + xbp_vsh_type_bytes(s->in[k].type);
            if (offset < XBP_RAM_SIZE && size <= XBP_RAM_SIZE - offset)
                base[k] = xbp_ram(XBP_KSEG | (u32)offset, (u32)size);
        }
    }
    viewport = s->std && !(g_xd.constant_mode & 0x10u);
    if (!s->n) xbp_d3d_wvp(wvp);
    int tracing = trace_enabled();
    u32 batch = s->n && vertices >= 4u && vp_batchable(s) ? vertices : 0;
    vstat(s, !s->n ? 0u : batch ? 1u : 2u, vertices, count);
    if (batch) {
        XbpVshBatch job = {s, base, stride, idx ? s_input_vertex : NULL, viewport};
        if (!tracing && !g_fcap_on && !fcap_draw_sink && g_xbp_max_draw == ~0u && !xbp_display.horplus) {
            xbp_d3d_submit(prim, NULL, vertices, idx ? s_draw_indices : NULL, count, !viewport, &job);
            return;
        }
        xbp_vsh_fill(&job, s_out, batch);
    }
    if (!s->n && batch < vertices) xbp_fixed_prepare();
    for (u32 i = batch; i < vertices; i++) {
        u32 vertex = idx ? s_input_vertex[i] : i;
        memset(out, 0, sizeof out);
        out[3][0] = out[3][1] = out[3][2] = out[3][3] = 1.0f;
        out[10][3] = 1.0f;
        for (u32 k = 0; k < 16u; k++) {
            v[k][0] = v[k][1] = v[k][2] = 0, v[k][3] = 1;
            if (base[k]) xbp_vsh_fetch(s->in[k].type, base[k] + (size_t)vertex * stride[k] + s->in[k].offset, v[k]);
        }
        if (s->n) run(s, v, out, viewport);
        else {
            for (u32 k = 0; k < 4u; k++) out[0][k] = v[0][0] * wvp[k] + v[0][1] * wvp[4u + k] + v[0][2] * wvp[8u + k] + wvp[12u + k];
            fixed_vertex(s, v, out);
            out[6][0] = xbp_point_size(v[0], s->in[6].used ? v[6] : NULL);
            out[5][0] = xbp_fog_coordinate(v[0], v[4][3], v[5][0]);
        }
        place(out, &s_out[i], s->n != 0, viewport);
    }
    if (tracing) trace(s, prim, vertices, count, idx ? s_input_vertex : NULL, base, stride);
    xbp_d3d_submit(prim, s_out, vertices, idx ? s_draw_indices : NULL, count, s->n && !viewport, NULL);
}

#include "xbp_d3d_vsh_constants.h"
const XbpD3dEntry xbp_vsh_entries[] = {
    {"D3DDevice_GetVertexShaderSize", h_shader_size},
    {"D3DDevice_CreateVertexShader", h_create}, {"D3DDevice_SetVertexShaderConstant1", h_c1},
    {"D3DDevice_SetVertexShaderConstant4", h_c4}, {"D3DDevice_SetVertexShaderConstantNotInlineFast", h_cn_fast},
    {"D3DDevice_SetVertexShaderConstantNotInline", h_cn_fast}, {"D3DDevice::SetVertexShaderConstant", h_cn},
    {"D3DDevice_SetVertexShaderConstant", h_cn}, {"D3DDevice_GetVertexShaderConstant", h_get},
    {"D3DDevice_SelectVertexShader", h_select}, {"D3DDevice_LoadVertexShader", h_nothing}, {NULL, NULL}};

int xbp_d3d_vsh_call(const char *name, XbCpu *c, u32 *ret)
{
    for (const XbpD3dEntry *e = xbp_vsh_entries; e->name; e++)
        if (!strcmp(e->name, name)) return e->h(c, ret);
    return -1;
}

#ifndef XBP_GPU_REPLAY
#include "xbp_rewind_internal.h"
void rw_shaders(RwState *s)
{
    u32 count = g_xbp_nvsh; /* immutable programs, append only */
    RW(g_xbp_nvsh); RW(g_xbp_vc);
    while (count > g_xbp_nvsh) {
        free(g_xbp_vsh[--count]);
        g_xbp_vsh[count] = NULL;
    }
}
#endif
