/* The QA snapshot's lowering of D3D8 clears, render state and draws onto NV097 methods (xbp_nv097.h). The kit's own
 * back and depth buffers have no guest memory: they take fixed UMA addresses at the top of the 64 MB, reported in GPU0 and
 * META. Vertex arrays (also DrawVerticesUP's) are read from UMA by DRAW_ARRAYS or ARRAY_ELEMENT32.
 * Nearest existing: xbp_d3d_draw.c draws the same calls on Direct3D 11. */
#include <string.h>
#include "xbp_nv097.h"

#define IS(x) (!strcmp(name, x))
#define SIMPLE(m) g_xd.simple[((m) - 0x300u) / 4u]
QaXboxGpu0 g_xbq_gpu;
XbqSkips g_xbq_skip;
static u32 s_zeta = 2u, s_cleared;

typedef struct Surf {
    u32 phys, pitch, fmt, w, h, swz;
} Surf;

f32x xbq_zscale(void) { return s_zeta == 1u ? 65535.0f : 16777215.0f; }

static u32 log2u(u32 v)
{
    u32 n = 0;
    while (v > 1u) v >>= 1, n++;
    return n;
}

/* An Xbox D3DFORMAT's colour byte as NV097_SET_SURFACE_FORMAT_COLOR */
static u32 color_format(u32 f)
{
    switch (f) {
    case 0x05: case 0x11: return 3u;                       /* R5G6B5 */
    case 0x02: case 0x03: case 0x10: case 0x1C: return 2u; /* X1R5G5B5_O1R5G5B5 */
    case 0x07: case 0x1E: return 4u;                       /* Xemu's pitched X8R8G8B8_Z8R8G8B8 */
    case 0x19: case 0x1F: return 9u;                       /* B8 */
    default: return 8u;                                    /* A8R8G8B8 */
    }
}
static int zeta16(u32 f) { return f == 0x2Cu || f == 0x2Du || f == 0x30u || f == 0x31u; }
static int zfloat(u32 f) { return f == 0x2Bu || f == 0x2Du || f == 0x2Fu || f == 0x31u; }

/* res: a surface or texture; zeta: the depth role. A buffer with no Data takes GPU0's address. */
static void surf(u32 res, int zeta, Surf *s)
{
    XbpTexInfo t = {0};
    int ok = res && xbp_tex_info(res, &t);
    memset(s, 0, sizeof *s);
    s->fmt = ok ? t.fmt : zeta ? 0x2Eu : 0x1Eu;
    if (ok && t.data && res != g_xd.backbuffer && res != g_xd.depth) {
        s->phys = t.data & XBP_RAM_MASK, s->w = t.w, s->h = t.h, s->swz = t.swizzled;
        s->pitch = t.swizzled || !t.pitch ? t.w * (t.bpp ? t.bpp / 8u : 4u) : t.pitch;
        return;
    }
    s->phys = zeta ? g_xbq_gpu.zeta_phys : g_xbq_gpu.color_phys;
    s->pitch = zeta ? g_xbq_gpu.zeta_pitch : g_xbq_gpu.color_pitch;
    s->w = g_xbq_gpu.width, s->h = g_xbq_gpu.height;
}

void xbq_begin(void)
{
    XbpTexInfo t;
    u32 w = g_xd.bb_w ? g_xd.bb_w : 640u, h = g_xd.bb_h ? g_xd.bb_h : 480u, pitch = (w * 4u + 63u) & ~63u;
    u32 bytes = pitch * h, color = xbp_tex_info(g_xd.backbuffer, &t) ? color_format(t.fmt) : 5u;
    memset(&g_xbq_gpu, 0, sizeof g_xbq_gpu), memset(&g_xbq_skip, 0, sizeof g_xbq_skip);
    g_xbq_gpu.width = w, g_xbq_gpu.height = h;
    g_xbq_gpu.color_format = color == 3u || color == 8u ? color : 4u;
    g_xbq_gpu.zeta_format = s_zeta = g_xd.depth && xbp_tex_info(g_xd.depth, &t) && zeta16(t.fmt) ? 1u : 2u;
    g_xbq_gpu.zeta_phys = (XBP_RAM_SIZE - bytes) & ~4095u;
    g_xbq_gpu.color_phys = (g_xbq_gpu.zeta_phys - bytes) & ~4095u;
    g_xbq_gpu.color_pitch = g_xbq_gpu.zeta_pitch = pitch;
    g_xbq_gpu.clear_color = 0xFF000000u, g_xbq_gpu.clear_depth = 0xFFFFFF00u;
    s_cleared = 0;
}

/* The bound colour and depth surfaces (clip, pitch, offsets) and CONTROL0; c: the colour surface */
static void surface(Surf *c)
{
    Surf z;
    u32 cf, zf, type;
    surf(g_xd.rt ? g_xd.rt : g_xd.backbuffer, 0, c);
    /* No depth attachment: keep all Z/S access disabled and the unused
     * descriptor in range even for targets taller than the main buffer. */
    if (g_xd.zs) surf(g_xd.zs, 1, &z);
    else z = (Surf){0, (c->w * 4u + 63u) & ~63u, 0x2Eu, c->w, c->h, 0};
    cf = color_format(c->fmt), zf = zeta16(z.fmt) ? 1u : 2u, s_zeta = zf;
    type = c->swz ? 2u | (log2u(c->w) << 8) | (log2u(c->h) << 16) : 1u;
    xbq_state(NV_SURFACE_FORMAT, cf | (zf << 4) | (type << 8));
    xbq_state(NV_SURFACE_PITCH, (c->pitch & 0xFFFFu) | (z.pitch << 16));
    xbq_state(NV_SURFACE_COLOR_OFFSET, c->phys);
    xbq_state(NV_SURFACE_ZETA_OFFSET, z.phys);
    xbq_state(NV_SURFACE_CLIP_H, c->w << 16);
    xbq_state(NV_SURFACE_CLIP_V, c->h << 16);
    xbq_state(NV_CONTROL0, !g_xd.zs ? 0u : 1u | (zfloat(z.fmt) ? 1u << 12 : 0) | (g_xd.zenable == 2u ? 1u << 16 : 0));
    xbq_target(c->phys, c->pitch * c->h);
    if (g_xd.zs) xbq_target(z.phys, z.pitch * z.h);
}

static f32x unit(f32x v) { return v < 0 ? 0 : v > 1.0f ? 1.0f : v; }

/* D3DDevice_Clear(Count, pRects, Flags, Color, Z, Stencil): D3DCLEAR flags are NV097_CLEAR_SURFACE's bits */
static void clear(u32 count, u32 rects, u32 flags, u32 argb, u32 zbits, u32 stencil)
{
    Surf c;
    f32x z;
    u32 zv, color = argb, n = rects && count && count <= 64u ? count : 1u;
    const s32 *r = rects && count && count <= 64u ? (const s32 *)xbp_ram(rects, count * 16u) : NULL;
    flags &= g_xd.zs ? 0xF3u : 0xF0u;
    if (!flags) return;
    memcpy(&z, &zbits, 4);
    surface(&c);
    zv = s_zeta == 1u ? (u32)(unit(z) * 65535.0f) : ((u32)(unit(z) * 16777215.0f) << 8) | (stencil & 255u);
    if (color_format(c.fmt) == 3u) color = ((argb >> 8) & 0xF800u) | ((argb >> 5) & 0x7E0u) | ((argb >> 3) & 31u);
    if (c.phys == g_xbq_gpu.color_phys && !s_cleared++) {
        g_xbq_gpu.clear_color = argb;
        if (flags & 3u) g_xbq_gpu.clear_depth = ((u32)(unit(z) * 16777215.0f) << 8) | (stencil & 255u);
    }
    xbq_state(NV_ZSTENCIL_CLEAR_VALUE, zv);
    xbq_state(NV_COLOR_CLEAR_VALUE, color);
    for (u32 i = 0; i < n; i++) {
        s32 x0 = r ? r[4 * i] : 0, y0 = r ? r[4 * i + 1] : 0;
        s32 x1 = r ? r[4 * i + 2] : (s32)c.w, y1 = r ? r[4 * i + 3] : (s32)c.h;
        x0 = x0 < 0 ? 0 : x0, y0 = y0 < 0 ? 0 : y0;
        x1 = x1 > (s32)c.w ? (s32)c.w : x1, y1 = y1 > (s32)c.h ? (s32)c.h : y1;
        if (x1 <= x0 || y1 <= y0) continue;
        xbq_method(NV_CLEAR_RECT_H, (u32)x0 | ((u32)(x1 - 1) << 16));
        xbq_method(NV_CLEAR_RECT_V, (u32)y0 | ((u32)(y1 - 1) << 16));
        xbq_method(NV_CLEAR_SURFACE, flags);
    }
}

/* The viewport also clips transformed vertices. Convert guest scissors
 * (including their complement) into disjoint bands before intersection. */
static u32 clips(const Surf *c, s32 rect[][4])
{
    const f32x *vp = g_xd.vp;
    s32 left = (s32)vp[0], top = (s32)vp[1];
    s32 right = (s32)(vp[0] + vp[2]), bottom = (s32)(vp[1] + vp[3]);
    u32 n = 1, used = 0;
    rect[0][0] = rect[0][1] = 0;
    rect[0][2] = (s32)c->w, rect[0][3] = (s32)c->h;
    if (g_xd.scissor_count) n = xbp_scissor_bands(rect, 64u, c->w, c->h);
    for (u32 i = 0; i < n; i++) {
        s32 *r = rect[i];
        if (r[0] < left) r[0] = left;
        if (r[1] < top) r[1] = top;
        if (r[2] > right) r[2] = right;
        if (r[3] > bottom) r[3] = bottom;
        if (r[2] <= r[0] || r[3] <= r[1]) continue;
        if (used != i) memcpy(rect[used], r, sizeof rect[i]);
        used++;
    }
    return used;
}

static void window_clip(const s32 rect[][4], u32 n)
{
    xbq_state(NV_WINDOW_CLIP_TYPE, 0);
    /* NV097 broadcasts each write through slot 7. The last rectangle
     * therefore fills all unused slots, even when the count shrinks. */
    for (u32 i = 0; i < n && i < 8u; i++) {
        const s32 *r = rect[i];
        xbq_method(NV_WINDOW_CLIP_H + 4u * i, (u32)r[0] | ((u32)(r[2] - 1) << 16));
        xbq_method(NV_WINDOW_CLIP_V + 4u * i, (u32)r[1] | ((u32)(r[3] - 1) << 16));
    }
}

/* The render states D3D8 keeps by NV097 method (SetRenderState_Simple), depth, stencil, culling, fog and points */
static void state(void)
{
    static const u16 simple[] = {0x300, 0x304, 0x310, 0x330, 0x334, 0x338, 0x33C, 0x340, 0x344, 0x348, 0x34C, 0x350,
                                 0x354, 0x358, 0x360, 0x364, 0x368, 0x36C, 0x370, 0x374, 0x378, 0x37C, 0x380, 0x384,
                                 0x388, 0x3A4, 0x3B8};
    u32 depth = g_xd.zs != 0, point[8];
    for (u32 i = 0; i < sizeof simple / sizeof simple[0]; i++) xbq_state(simple[i], SIMPLE(simple[i]));
    xbq_state(NV_DEPTH_TEST_ENABLE, depth && g_xd.zenable);
    xbq_state(NV_DEPTH_MASK, depth ? SIMPLE(0x35Cu) : 0);
    xbq_state(NV_STENCIL_TEST_ENABLE, depth ? g_xd.stencil != 0 : 0);
    xbq_state(NV_CULL_FACE_ENABLE, g_xd.cull != 0);
    if (g_xd.cull) xbq_state(NV_CULL_FACE, g_xd.cull == g_xd.front ? 0x404u : 0x405u);
    xbq_state(NV_FRONT_FACE, g_xd.front);
    xbq_state(NV_FRONT_POLYGON_MODE, g_xd.fill);
    xbq_state(NV_BACK_POLYGON_MODE, g_xd.fill);
    xbq_state(NV_FOG_MODE, g_xd.fog.mode);
    xbq_state(NV_FOG_GEN_MODE, g_xd.fog.gen);
    xbq_state(NV_FOG_ENABLE, g_xd.fog.enable);
    xbq_state(NV_FOG_COLOR, g_xd.fog.color);
    for (u32 i = 0; i < 3u; i++) xbq_statef(NV_FOG_PARAMS + 4u * i, g_xd.fog.params[i]);
    for (u32 i = 0; i < 4u; i++) xbq_statef(NV_FOG_PLANE + 4u * i, g_xd.fog.plane[i]);
    {
        f32x size;
        memcpy(&size, &g_xd.point.size, 4);
        xbq_state(NV_POINT_SIZE, (u32)(unit(size / 63.875f) * 511.0f)); /* unsigned 6.3 pixels */
    }
    xbq_state(NV_POINT_PARAMS_ENABLE, g_xd.point.scale != 0);
    xbq_state(NV_POINT_SMOOTH_ENABLE, g_xd.point.sprite != 0);
    point[0] = g_xd.point.a, point[1] = g_xd.point.b, point[2] = g_xd.point.c, point[3] = g_xd.point.max_size;
    point[4] = g_xd.point.min_size, point[5] = g_xd.point.size, point[6] = point[7] = 0;
    xbq_states(NV_POINT_PARAMS, point, 8u);
    xbq_statef(NV_CLIP_MIN, g_xd.vp[4] * xbq_zscale());
    xbq_statef(NV_CLIP_MAX, g_xd.vp[5] * xbq_zscale());
}

/* Everything a draw reads, then its arrays. idx: count indices (16-bit, from first) or NULL for vertices
 * first..first+n; up: DrawVerticesUP's guest data (stream 0) or 0 */
static void draw(u32 prim, u32 first, u32 n, const u16 *idx, u32 count, u32 up, u32 up_stride)
{
    XbqVertex vx;
    Surf c;
    u32 lo = first, hi = first + n, done = 0, upload = 0;
    if (prim - 1u >= 10u || !n || !count) return;
    xbp_d3d_tss_sync();
    if (idx) {
        lo = 0xFFFFu, hi = 0;
        for (u32 i = 0; i < count; i++) lo = idx[i] < lo ? idx[i] : lo, hi = idx[i] >= hi ? idx[i] + 1u : hi;
    }
    surface(&c);
    s32 rect[64][4];
    u32 bands = clips(&c, rect);
    if (!bands) return;
    state();
    xbq_textures();
    xbq_combiners();
    if (!xbq_vertex(&vx, up ? up_stride : 0)) return;
    if (up) {
        if (!hi || up_stride > XBP_RAM_SIZE / hi) return;
        upload = xbq_upload(up, hi * up_stride);
    }
    for (u32 a = 0; a < 16u; a++) {
        u32 k = vx.stream[a], base = 0, stride = vx.stride[a], at = 0;
        if (up && k == 0) at = upload + vx.offset[a];
        else if (k < 16u) {
            u32 vb = g_xd.stream[k];
            if (!vb || !xbp_ram(vb, 12u)) k = ~0u;
            else {
                base = rd32(vb + 4u) & XBP_RAM_MASK;
                base += idx ? g_xd.base_vertex * stride : 0;
                at = base + vx.offset[a];
                if (!(done & (1u << k))) xbq_ram(base + lo * stride, (hi - lo) * stride + 16u), done |= 1u << k;
            }
        }
        xbq_state(NV_VERTEX_ARRAY_FORMAT + 4u * a, k < 16u ? vx.fmt[a] | (stride << 8) : 0x02u);
        xbq_state(NV_VERTEX_ARRAY_OFFSET + 4u * a, k < 16u ? at : 0);
    }
    for (u32 band = 0; band < bands; band += 8u) {
        window_clip(rect + band, bands - band);
        xbq_method(NV_BEGIN_END, prim); /* D3DPRIMITIVETYPE is NV097_SET_BEGIN_END_OP */
        if (idx)
            for (u32 i = 0; i < count; i++) xbq_method(NV_ARRAY_ELEMENT32, idx[i]);
        else
            for (u32 s = first; s < first + n; s += 256u) {
                u32 m = first + n - s < 256u ? first + n - s : 256u;
                xbq_method(NV_DRAW_ARRAYS, ((m - 1u) << 24) | (s & 0xFFFFFFu));
            }
        xbq_method(NV_BEGIN_END, 0);
    }
}

static const u16 *indices(u32 addr, u32 count)
{
    return count && count <= XBP_RAM_SIZE / 2u ? (const u16 *)xbp_ram(addr, count * 2u) : NULL;
}

void xbq_call(const char *name, const XbCpu *c)
{
    if (IS("D3DDevice_Clear")) clear(D3A(0), D3A(1), D3A(2), D3A(3), D3A(4), D3A(5));
    else if (IS("D3DDevice_DrawVertices")) draw(D3A(0), D3A(1), D3A(2), NULL, D3A(2), 0, 0);
    else if (IS("D3DDevice_DrawVerticesUP")) {
        if (D3A(3) && D3A(1) <= XBP_RAM_SIZE / D3A(3) && xbp_ram(D3A(2), D3A(1) * D3A(3)))
            draw(D3A(0), 0, D3A(1), NULL, D3A(1), D3A(2), D3A(3));
    } else if (IS("D3DDevice_DrawIndexedVertices")) {
        const u16 *ix = indices(D3A(2), D3A(1));
        if (ix) draw(D3A(0), 0, 1u, ix, D3A(1), 0, 0);
    } else if (IS("D3DDevice_DrawIndexedVerticesUP")) {
        const u16 *ix = indices(D3A(2), D3A(1));
        if (ix && D3A(4) && D3A(3)) draw(D3A(0), 0, 1u, ix, D3A(1), D3A(3), D3A(4));
    } else if (IS("D3DDevice_End")) g_xbq_skip.immediate++;
    else if (IS("D3DDevice_RunPushBuffer")) g_xbq_skip.push++;
    else if (IS("D3DDevice_CopyRects")) g_xbq_skip.copy++;
}
