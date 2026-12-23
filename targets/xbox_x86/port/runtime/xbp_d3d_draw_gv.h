/* --xbox-gpu-vertex (xbp_d3d_gv.h) for FVF draws, included by xbp_d3d_draw.c: stream 0's FVF layout becomes a
 * fixed-function declaration (position in0, normal in2, diffuse in3, specular in4, point size in6, texture sets in9 ..
 * in12) that the fixed-function shader draws by xform's rules (xbp_d3d_gv_fixed.h, flag 512). Pretransformed vertices,
 * a stride shorter than the layout and every draw xbp_gv_fvf declines keep xform. */
#include "xbp_d3d_gv.h"
void xbp_d3d_wvp(f32x *o)
{
    f32x vp[16];
    mat_mul(g_xd.xf[6], g_xd.xf[0], vp), mat_mul(vp, g_xd.xf[1], o);
}

static void xform(const Layout *l, const u8 *v, const f32x *m, XbpHv *o);
static const Layout *s_ref_layout;
static f32x s_ref_wvp[16];

/* Measurement only (XBP_GV_CHECK): the CPU path's vertex */
static void fvf_reference(const u8 *v, XbpHv *o) { xform(s_ref_layout, v, s_ref_wvp, o); }

static void fvf_input(XbpVsh *d, u32 k, u32 offset, u32 type, u32 *end)
{
    d->in[k].used = 1, d->in[k].stream = 0, d->in[k].offset = offset, d->in[k].type = type;
    if (offset + xbp_vsh_type_bytes(type) > *end) *end = offset + xbp_vsh_type_bytes(type);
}

/* 1 when the GPU drew it; 0 with g_xbp_vertex_path set: the CPU path */
static int draw_gv(u32 prim, const u8 *src, u32 nsrc, const Layout *l, const u16 *idx, u32 count)
{
    static XbpVsh d;
    u32 end = 0, off = l->tex;
    g_xbp_vertex_path = VP_FVF;
    if (!xbp_gv_on()) return 0;
    if (l->rhw) return g_xbp_vertex_path = VP_FVF_RHW, 0;
    memset(d.in, 0, sizeof d.in);
    fvf_input(&d, 0, 0, 0x32u, &end);
    if (l->normal) fvf_input(&d, 2, l->normal, 0x32u, &end);
    if (l->diff != ~0u) fvf_input(&d, 3, l->diff, 0x40u, &end);
    if (l->spec != ~0u) fvf_input(&d, 4, l->spec, 0x40u, &end);
    if (l->point) fvf_input(&d, 6, l->point, 0x12u, &end);
    for (u32 k = 0; k < l->tex_count; k++) {
        u32 n = sizes[(l->tex_sizes >> (2u * k)) & 3u];
        fvf_input(&d, 9u + k, off, n << 4 | 2u, &end);
        off += 4u * n;
    }
    if (end > l->stride) return g_xbp_vertex_path = VP_UNSUPPORTED, 0;
    s_ref_layout = l;
    xbp_d3d_wvp(s_ref_wvp);
    return xbp_gv_fvf(&d, prim, src, nsrc, l->stride, idx, count, fvf_reference);
}
