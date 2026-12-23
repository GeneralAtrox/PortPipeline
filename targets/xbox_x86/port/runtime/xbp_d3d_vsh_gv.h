/* --xbox-gpu-vertex (xbp_d3d_gv.h), the state side, included by xbp_d3d_vsh.c: a draw the GPU shaders cover is sent
 * with its raw vertices and a record of the state they read; every other draw keeps the CPU path. Not covered: tracing,
 * frame capture, replay draw limits, flat Hor+ UI, pass dumps and channel taps (they read host vertices), spot lights,
 * attenuated points, and programs the batch path does not take (constant writes, EXP/LOG/LIT). */
#include "xbp_d3d_gv.h"
#include "xbp_d3d_vsh_gvgen.h"
#include "xbp_d3d_vstat.h"
static GvRecord s_gv_rec;
static XbpGvDraw s_gv;
static struct { u32 n, code[INSN_MAX][4], types[16]; void *vs; } s_gv_prog[64]; /* vs: xbp_gv_request's handle */
static struct { u32 types[16]; void *vs; } s_gv_fix[32];
static u32 s_gv_fix_n;
static void (*s_gv_fvf_ref)(const u8 *v, XbpHv *o); /* set: an FVF draw (xbp_gv_fvf), FVF rules */

static void gv_mat_mul(const f32x *a, const f32x *b, f32x *o) /* xbp_d3d_draw.c's mat_mul */
{
    for (u32 r = 0; r < 4u; r++)
        for (u32 k = 0; k < 4u; k++)
            o[r * 4u + k] = a[r * 4u] * b[k] + a[r * 4u + 1u] * b[4u + k] + a[r * 4u + 2u] * b[8u + k] + a[r * 4u + 3u] * b[12u + k];
}

/* The fixed-function shader for this declaration's formats, asked for once; NULL (CPU path) past 32 declarations */
static void *gv_fixed_vs(const u32 *types)
{
    GvText t = {0};
    for (u32 i = 0; i < s_gv_fix_n; i++)
        if (!memcmp(s_gv_fix[i].types, types, sizeof s_gv_fix[i].types)) return s_gv_fix[i].vs;
    if (s_gv_fix_n == 32u) {
        g_xbp_vertex_path = VP_DECL_LIMIT;
        return NULL;
    }
    ULONGLONG t0 = GetTickCount64();
    gv_fetch_hlsl(&t, types);
    memcpy(s_gv_fix[s_gv_fix_n].types, types, sizeof s_gv_fix[0].types);
    void *vs = s_gv_fix[s_gv_fix_n++].vs = t.s ? xbp_gv_request(t.s, 1) : NULL;
    port_log("d3d: GPU vertex fixed-function shader %u %s in %llu ms\n", s_gv_fix_n, vs ? "asked for" : "NOT asked for, CPU path",
             GetTickCount64() - t0);
    free(t.s);
    return vs;
}

static void *gv_program(const XbpVsh *s, const u32 *types)
{
    u32 at = (g_xd.vshader >> 1) & 63u;
    if (s_gv_prog[at].n != s->n || memcmp(s_gv_prog[at].code, s->code, s->n * sizeof s->code[0]) ||
        memcmp(s_gv_prog[at].types, types, sizeof s_gv_prog[at].types)) {
        ULONGLONG t = GetTickCount64();
        char *body = gv_program_hlsl(vp_plan(s), types);
        s_gv_prog[at].n = s->n;
        memcpy(s_gv_prog[at].types, types, sizeof s_gv_prog[at].types);
        memcpy(s_gv_prog[at].code, s->code, s->n * sizeof s->code[0]);
        s_gv_prog[at].vs = body ? xbp_gv_request(body, 0) : NULL;
        port_log("d3d: GPU vertex program %08x (%u instructions) %s in %llu ms\n", g_xd.vshader, s->n,
                 s_gv_prog[at].vs ? "asked for" : "NOT asked for, CPU path", GetTickCount64() - t);
        free(body);
    }
    return s_gv_prog[at].vs;
}

static int gv_fixed(GvRecord *r, const XbpVsh *s)
{
    u64 enabled = ((u64)g_xd.lights_high << 32) | g_xd.lights_on;
    u32 count = 0, normal = s->in[2].used != 0;
    xbp_fixed_prepare();
    xbp_d3d_wvp(r->wvp);
    memcpy(r->world, g_xd.xf[6], sizeof r->world), memcpy(r->view, g_xd.xf[0], sizeof r->view);
    gv_mat_mul(g_xd.xf[6], g_xd.xf[0], r->wv);
    for (u32 k = 0; k < 4u; k++) {
        memcpy(r->tex[k], g_xd.xf[k + 2u], sizeof r->tex[k]);
        r->coord[k] = g_xd.tss[k][XBP_TSS_TEXCOORD], r->xf[k] = g_xd.tss[k][21];
        if (k < 3u) memcpy(r->cof[k], s_fixed.cof[k], 3u * sizeof(f32x)), r->cof[k][3] = 0;
        r->ambient[k] = k < 3u ? (f32x)((g_xd.ambient >> (16u - 8u * k)) & 255u) : 0;
    }
    int lit = g_xd.lighting == 1u || (!s_gv_fvf_ref && !g_xd.lighting && normal && (g_xd.lights_on || g_xd.lights_high));
    r->flags[0] |= (s_fixed.flip ? 1u : 0) | (lit ? 2u : 0) | (g_xd.color_vertex ? 4u : 0) | (s->in[6].used ? 32u : 0) |
                   (normal ? 64u : 0) | (s->in[3].used ? 128u : 0) | (s->in[4].used ? 256u : 0) |
                   (s_gv_fvf_ref ? 512u : 0);
    r->flags[1] = g_xd.fog.gen, r->flags[2] = g_xd.fog.enable;
    r->sources[0] = g_xd.diffuse_source, r->sources[1] = g_xd.ambient_source, r->sources[2] = g_xd.emissive_source;
    memcpy(r->fog_plane, g_xd.fog.plane, sizeof r->fog_plane);
    memcpy(r->mat_diffuse, g_xd.material.diffuse, 16), memcpy(r->mat_ambient, g_xd.material.ambient, 16);
    memcpy(r->mat_emissive, g_xd.material.emissive, 16);
    for (u32 slot = 0; enabled && slot < 8u; slot++, enabled &= enabled - 1u) {
        unsigned long i;
        _BitScanForward64(&i, enabled);
        const XbpLight *l = xbp_light(i);
        GvLight *g = &r->light[slot];
        if (l->type == 2u) return 0; /* spot: powf */
        memcpy(g->diffuse, l->diffuse, 16), memcpy(g->ambient, l->ambient, 16);
        memcpy(g->position, l->position, 12), g->position[3] = l->range;
        memcpy(g->dir, s_fixed.dir[slot], 12), g->dir[3] = 0;
        memcpy(g->att, l->attenuation, 12), memcpy(&g->att[3], &l->type, 4);
        count++;
    }
    r->flags[3] = count;
    return 1;
}

/* XBP_GV_CHECK=1, or 1@FRAME: from that frame on, so a late scene is reached at full speed */
static int gv_check_wanted(void)
{
    static int on = -1;
    static u32 from;
    if (on < 0) {
        char e[16] = {0};
        GetEnvironmentVariableA("XBP_GV_CHECK", e, sizeof e);
        on = e[0] == '1';
        if (on && e[1] == '@') from = (u32)strtoul(e + 2, NULL, 10);
    }
    return on && g_xd.frames >= from;
}

/* Measurement only (XBP_GV_CHECK): the CPU path's host vertices for the vertices the GPU draws, by its functions */
static void gv_reference(const XbpVsh *s, const GvRecord *r, u32 span, int viewport)
{
    static XbpHv *chk;
    static u16 *list;
    static u32 cap;
    if (span > 65535u) return;
    if (span > cap) {
        free(chk), free(list);
        chk = (XbpHv *)malloc(sizeof *chk * span), list = (u16 *)malloc(sizeof *list * span), cap = chk && list ? span : 0;
        if (!cap) return;
    }
    for (u32 i = 0; i < span; i++) list[i] = s_gv.gather ? s_gv.gather[i] : (u16)i;
    if (s->n) {
        XbpVshBatch job = {s, s_gv.base, s_gv.stride, list, viewport};
        xbp_vsh_fill(&job, chk, span);
    } else if (s_gv_fvf_ref)
        for (u32 i = 0; i < span; i++) s_gv_fvf_ref(s_gv.base[0] + (size_t)list[i] * s_gv.stride[0], &chk[i]);
    else
        for (u32 i = 0; i < span; i++) {
            f32x v[16][4], out[13][4];
            memset(out, 0, sizeof out);
            out[3][0] = out[3][1] = out[3][2] = out[3][3] = 1.0f, out[10][3] = 1.0f;
            for (u32 k = 0; k < 16u; k++) {
                v[k][0] = v[k][1] = v[k][2] = 0, v[k][3] = 1;
                if (s_gv.base[k]) xbp_vsh_fetch(s->in[k].type, s_gv.base[k] + (size_t)list[i] * s_gv.stride[k] + s->in[k].offset, v[k]);
            }
            for (u32 k = 0; k < 4u; k++) out[0][k] = v[0][0] * r->wvp[k] + v[0][1] * r->wvp[4u + k] + v[0][2] * r->wvp[8u + k] + r->wvp[12u + k];
            fixed_vertex(s, v, out);
            out[6][0] = xbp_point_size(v[0], s->in[6].used ? v[6] : NULL);
            out[5][0] = xbp_fog_coordinate(v[0], v[4][3], v[5][0]);
            place(out, &chk[i], 0, viewport);
        }
    s_gv.check = chk;
}

/* A vertex's output W as the CPU path makes it (place(): a program's 0 becomes 1) */
static f32x gv_w(const XbpVsh *s, u32 vertex, int viewport, const GvRecord *r)
{
    if (s->n) {
        u16 one = (u16)vertex;
        XbpHv hv;
        XbpVshBatch job = {s, s_gv.base, s_gv.stride, &one, viewport};
        xbp_vsh_fill(&job, &hv, 1);
        return hv.p[3];
    }
    f32x v[4] = {0, 0, 0, 1};
    if (s_gv.base[0]) xbp_vsh_fetch(s->in[0].type, s_gv.base[0] + (size_t)vertex * s_gv.stride[0] + s->in[0].offset, v);
    return v[0] * r->wvp[3] + v[1] * r->wvp[7] + v[2] * r->wvp[11] + r->wvp[15];
}

/* Hor+ (xbp_d3d_scale.h perspective()) over the draw's vertices in the CPU path's order, stopping at the first W that
 * differs: a scene draw is widened in the shader; a flat one (UI, fades) keeps the CPU path for covers_screen, fit_ui */
static int gv_scene(const XbpVsh *s, const u16 *idx, u32 count, u32 n, int viewport, const GvRecord *r)
{
    int pre = s->n && !viewport;
    u32 total = idx ? count : n;
    f32x w0 = 0;
    if (!pre && !(g_xd.vshader & 1u) && g_xd.xf[1][11] != 0 && g_xd.xf[1][15] == 0) return 1;
    for (u32 i = 0; i < total; i++) {
        f32x w = gv_w(s, idx ? idx[i] : i, viewport, r);
        if (!i) w0 = w;
        else if (w != w0) return 1;
    }
    return !pre && total && w0 > 0 && (w0 < 0.999f || w0 > 1.001f);
}

static int gv_cpu(XbpVertexPath reason)
{
    g_xbp_vertex_path = reason;
    return 0;
}

/* 1 when the GPU drew it (or dropped it as the CPU path would); 0: take the CPU path */
static int gv_draw(const XbpVsh *s, u32 prim, u32 first, u32 n, const u8 *up, u32 up_stride, const u16 *idx, u32 count)
{
    GvRecord *r = &s_gv_rec;
    u32 lo = 0, hi = n - 1u, pitch = 0;
    int viewport = s->std && !(g_xd.constant_mode & 0x10u);
    if (!xbp_gv_on() || !count) return 0;
    if (!xbp_gv_ready()) return gv_cpu(VP_UNAVAILABLE);
    if (g_wide_check || trace_enabled() || g_fcap_on || fcap_draw_sink || g_xbp_max_draw != ~0u || g_xbp_passes_on || g_xbp_chan_on)
        return gv_cpu(VP_DIAGNOSTICS);
    memset(r, 0, offsetof(GvRecord, wvp));
    memset(&s_gv, 0, sizeof s_gv);
    if (s->n && !vp_batchable(s)) return gv_cpu(VP_UNSUPPORTED);
    if (g_xd.point.scale == 1u && (!s->n || !vp_plan(s)->writes_size)) return gv_cpu(VP_POINT_SCALE);
    if (!s->n && !gv_fixed(r, s)) return gv_cpu(VP_SPOT);
    if (idx) {
        lo = 0xFFFFu, hi = 0;
        for (u32 k = 0; k < count; k++) lo = idx[k] < lo ? idx[k] : lo, hi = idx[k] > hi ? idx[k] : hi;
        if (hi >= n) return gv_cpu(VP_INDICES);
    }
    for (u32 k = 0; k < 16u; k++) {
        u32 st = s->in[k].stream, vb = g_xd.stream[st], bytes = xbp_vsh_type_bytes(s->in[k].type);
        if (!s->in[k].used) continue;
        if (up) {
            s_gv.stride[k] = up_stride;
            if (!st && s->in[k].offset + bytes <= up_stride) s_gv.base[k] = up;
        } else if (vb) {
            u64 offset, size;
            s_gv.stride[k] = g_xd.stride[st];
            offset = (rd32(vb + 4u) & XBP_RAM_MASK) + (u64)first * s_gv.stride[k];
            size = (u64)(n - 1u) * s_gv.stride[k] + s->in[k].offset + bytes;
            if (offset < XBP_RAM_SIZE && size <= XBP_RAM_SIZE - offset) s_gv.base[k] = xbp_ram(XBP_KSEG | (u32)offset, (u32)size);
        }
        if (!s_gv.base[k]) continue;
        r->in[k][1] = s_gv.stride[k], r->in[k][2] = s->in[k].offset, r->in[k][3] = s->in[k].type | 0x10000u;
        pitch = s_gv.stride[k] > pitch ? s_gv.stride[k] : pitch;
    }
    {
        u32 types[16];
        for (u32 k = 0; k < 16u; k++) types[k] = r->in[k][3];
        int pending;
        g_xbp_vertex_path = VP_FAILED;
        void *shader = s->n ? gv_program(s, types) : gv_fixed_vs(types);
        s_gv.vs = xbp_gv_vs(shader, &pending);
        if (!s_gv.vs) return gv_cpu(pending ? VP_PENDING : g_xbp_vertex_path);
        s_gv.fixed = !s->n;
    }
    if (xbp_display.horplus && !(s_gv.scene = gv_scene(s, idx, count, n, viewport, r))) return gv_cpu(VP_UI);
    const u16 *order = idx;
    u32 nv = hi + 1u, span = hi - lo + 1u;
    if (idx && span > 2u * count + 64u) {
        if (!(s_gv.gathered = remap_vertices(idx, count, n))) return gv_cpu(VP_INDICES);
        s_gv.gather = s_input_vertex, order = s_draw_indices, nv = s_gv.gathered, lo = 0, span = nv;
    } else if (lo)
        for (u32 k = 0; k < 16u; k++)
            if (s_gv.base[k]) s_gv.base[k] += (size_t)lo * s_gv.stride[k];
    if ((u64)span * (pitch ? pitch : 1u) > (8u << 20)) return gv_cpu(VP_SPAN);
    r->flags[0] |= viewport ? 8u : 0;
    if (gv_check_wanted()) gv_reference(s, r, span, viewport); /* measurement only */
    r->misc[0] = xbp_point_size(NULL, NULL);
    {
        u32 bw, bh;
        xbp_target_size(&bw, &bh);
        r->misc[1] = (f32x)bw, r->misc[2] = (f32x)bh;
    }
    s_gv.record = r, s_gv.lo = lo, s_gv.span = span;
    g_xbp_vertex_path = s->n ? VP_PROGRAM : s_gv_fvf_ref ? VP_FVF_GPU : VP_FIXED;
    g_xbp_gv = &s_gv;
    xbp_d3d_submit(prim, NULL, nv, order, count, s->n && !viewport, NULL);
    g_xbp_gv = NULL;
    if (s_gv.retry) return gv_cpu(VP_UPLOAD);
    return 1;
}

int xbp_gv_fvf(const XbpVsh *d, u32 prim, const u8 *src, u32 n, u32 stride, const u16 *idx, u32 count,
               void (*ref)(const u8 *v, XbpHv *o))
{
    s_gv_fvf_ref = ref;
    int drawn = gv_draw(d, prim, 0, n, src, stride, idx, count);
    s_gv_fvf_ref = NULL;
    return drawn;
}
