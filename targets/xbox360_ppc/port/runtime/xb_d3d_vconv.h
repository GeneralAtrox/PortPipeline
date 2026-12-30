/* xb_d3d.c, the conversion of a draw's vertices into the host's rows of four floats (one translation unit with it; here for the 400-line cap).
 * vtx_convert_old is the loop draw_vertices always had: every element read and converted where it is. With XB_VTX_OLD=1 (xb_d3d_tex.h) it is the
 * only path. XB_VTX_CHECK=1 converts every draw again with it, cached or not, and counts the bytes that differ from what goes to the device */

/* A draw's host rows. A draw that may be kept (it has a key) gets its own block, which the vertex cache then owns; any other converts into this
 * thread's pool, grown as a draw needs (the calloc and free of every draw's block went with them). Both conversions write every byte of n * nat * 16;
 * a draw with no inputs has its n rows zeroed, as calloc gave */
static __declspec(thread) float *s_vpool;
static __declspec(thread) size_t s_vpool_n;

static float *vtx_out(unsigned n, unsigned nat, int own)
{
    size_t nf = (size_t)n * (nat ? nat : 1) * 4;
    float *v;
    if (own) v = (float *)draw_alloc(nf * sizeof(float) + 16);
    else {
        if (nf > s_vpool_n) {
            free(s_vpool);
            s_vpool_n = nf > 2 * s_vpool_n ? nf : 2 * s_vpool_n, s_vpool = (float *)malloc(s_vpool_n * sizeof(float) + 16);
        }
        v = s_vpool;
    }
    if (!v) xb_stop("d3d_draw", "no memory for a draw's vertices", (u32)nf);
    if (!nat) memset(v, 0, nf * sizeof(float));
    return v;
}

static void vtx_out_done(float *v)
{
    if (v != s_vpool) free(v);
}

static void vtx_convert_old(const XbDecl *d, unsigned n, unsigned nat, u32 p, u32 stride, float *v)
{
    unsigned i, k;
#if defined(XB_D3D_HEADERS_2417) || defined(XB_GUEST_VERTEX_DECL)
    const XbShader *vs = xb_shader_find(s_vs_container);
    u32 divisor = vs ? vs->fetch_divisor : 0, quotient = vs ? vs->fetch_quotient : 0;
#endif
    for (i = 0; i < n; i++) {
        for (k = 0; k < nat; k++) {
            float *o = v + ((size_t)i * nat + k) * 4;
            u32 at = p + i * stride + d->el[k].offset, fmt = d->el[k].type & 0x3F;
            o[3] = 1.0f;
            if (d == &s_from_fetch) {   /* the selects: 0..3 a component, 4 zero, 5 one; 7 kept, which the HLSL never reads */
                float f[4];
                unsigned m;
                if (s_from_stream[k]) at = s_from_index[k] ? stream_indexed(k, v + (size_t)i * nat * 4, i) : stream_vertex(s_from_stream[k], i, d->el[k].offset, s_from_w2[k]);
                if (!at) f[0] = f[1] = f[2] = 0.0f, f[3] = 1.0f;
                else if (!fetch_adjusted(at, s_from_w1[k], f)) { free(v); xb_stop("d3d_draw", "a vertex fetch format the host has no case for", s_from_w1[k]); }
                for (m = 0; m < 4; m++) {
                    u32 sel = (s_from_w1[k] >> (3 * m)) & 7u;
                    o[m] = sel < 4 ? f[sel] : sel == 5 ? 1.0f : 0.0f;
                }
            }
#if defined(XB_D3D_HEADERS_2417) || defined(XB_GUEST_VERTEX_DECL)
            else {   /* 2417 declaration: format, sign/integer bits 8..9, component selects 10..21. */
                u32 type = d->el[k].type, stream = d->el[k].stream, swz = type >> 10;
                float f[4] = {0.0f, 0.0f, 0.0f, 1.0f};
                unsigned m;
                if (type == 0xffu) { memcpy(o, f, sizeof f); continue; }   /* an absent declaration semantic reads (0,0,0,1) */
                if (stream >= sizeof s_stream / sizeof s_stream[0])
                    xb_stop("d3d_draw", "a vertex declaration stream past the device slots", stream);
                if (divisor) {
                    u32 index = s_vindex ? s_vindex[i] : s_vfirst + i;
                    u32 element = quotient & (1u << k) ? index / divisor : index % divisor;
                    at = stream_element(stream, element, d->el[k].offset, s_stream[stream].stride / 4u);
                } else if (stream) at = stream_vertex(stream, i, d->el[k].offset, s_stream[stream].stride / 4u);
                if (at && !fetch_components(at, (fmt << 16) | ((type & 0x300u) << 4), f)) {
                    free(v);
                    xb_stop("d3d_draw", "a vertex element format the host has no case for", type);
                }
                for (m = 0; m < 4; m++, swz >>= 3) {
                    u32 sel = swz & 7u;
                    if (sel < 4 && (type & 0xc0u) == 0x40u) sel ^= 1u;   /* the 2417 patcher's halfword order */
                    o[m] = sel < 4 ? f[sel] : sel == 5 ? 1.0f : 0.0f;
                }
            }
#else
            else if (d->el[k].type == 0xffu) { /* Missing XG semantic: (0,0,0,1). */
                o[0] = o[1] = o[2] = 0;
            } else if (fmt >= 36 && fmt <= 38) {   /* 32-bit float, 1 to 4 of them */
                unsigned m, nc = fmt == 38 ? 4 : fmt - 35;   /* 36 one, 37 two, 38 four */
                for (m = 0; m < 4; m++) o[m] = m < nc ? 0.0f : (m == 3 ? 1.0f : 0.0f);
                for (m = 0; m < nc; m++) {
                    u32 w = rd32(at + 4 * m);
                    memcpy(&o[m], &w, 4);
                }
            } else if (fmt == 57) {          /* three 32-bit floats */
                unsigned m;
                for (m = 0; m < 3; m++) {
                    u32 w = rd32(at + 4 * m);
                    memcpy(&o[m], &w, 4);
                }
            } else if (fmt == 31 || fmt == 32) {   /* packed half floats in declaration memory order */
                float f[4] = {0.0f, 0.0f, 0.0f, 1.0f};
                u32 swz = d->el[k].type >> 10;
                unsigned m, nc = fmt == 31 ? 2 : 4;
                for (m = 0; m < nc; m++) f[m] = half_value(rd16(at + 2 * m));
                for (m = 0; m < 4; m++, swz >>= 3) {
                    u32 sel = swz & 7u;
                    o[m] = sel < 4 ? f[sel] : sel == 5 ? 1.0f : 0.0f;
                }
            } else if (fmt == 6) {           /* four 8-bit unsigned normalised; D3DCOLOR is ARGB in the word */
                u32 c = rd32(at);
                o[0] = ((c >> 16) & 255) / 255.0f;
                o[1] = ((c >> 8) & 255) / 255.0f;
                o[2] = (c & 255) / 255.0f;
                o[3] = ((c >> 24) & 255) / 255.0f;
            } else {
                free(v);
                xb_stop("d3d_draw", "a vertex element format the host has no case for", d->el[k].type);
            }
#endif
        }
    }
}

/* The per-draw conversion of a draw with no declaration (Too Human's: the fetches its Bind patched, s_from_fetch). The old loop asked, for every
 * element of every vertex, what its fetch reads: the format through fetch_components' switch, a 16-bit float through ldexpf, another stream's
 * fetch constant from the device and whether its element is committed memory (stream_element, guest_readable). Here each fetch is planned once a
 * draw: its format and selects; another stream's base, with all the elements the draw reaches found committed in one ask (else the old loop
 * converts the draw, and logs as it did); an indexed fetch keeps stream_indexed, with its reach asked about once (s_ix_reach). An indexed draw's
 * stream 0 is read where the gather would copy it from (s_lazy), so the copy is skipped, unless an element runs past the stride. Half floats and
 * the 8-bit formats come from tables filled by half_value and fetch_components' own expressions, so every value is the same float.
 * 0: the draw has something the plan does not cover, and the caller uses vtx_convert_old */
#ifndef __clang__
#pragma optimize("t", on)   /* the kit builds /O1; these few hot functions for speed (/fp:strict still holds) */
#endif
typedef struct { u32 src, base, sz, off, fmt, nc, t; u32 sel[4]; } VxPlan;   /* src: 0 stream 0 at p, 3 stream 0 at the gather's source, 1 another stream, 2 an indexed fetch */

static float s_vx_half[65536], s_vx_byte[4][256];   /* s_vx_byte[signed | integer << 1][byte] */
static INIT_ONCE s_vx_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK vx_tables(PINIT_ONCE once, PVOID arg, PVOID *ctx)
{
    u32 h, b, t;
    (void)once, (void)arg, (void)ctx;
    for (h = 0; h < 65536u; h++) s_vx_half[h] = half_value(h);
    for (t = 0; t < 4u; t++)
        for (b = 0; b < 256u; b++) {   /* fetch_components' case 6, per component */
            float c = (t & 1u) ? (float)(signed char)b : (float)b;
            if (!(t & 2u)) c = (t & 1u) ? (c < -127.0f ? -1.0f : c / 127.0f) : c / 255.0f;
            s_vx_byte[t][b] = c;
        }
    return TRUE;
}

static __forceinline void vx_decode(const VxPlan *e, u32 at, float c[4])   /* fetch_components for a planned format */
{
    u32 i, x;
    c[0] = c[1] = c[2] = 0.0f;
    c[3] = 1.0f;
    switch (e->fmt) {
    case 36: case 37: case 38: case 57:
        for (i = 0; i < e->nc; i++) { x = rd32(at + 4 * i); memcpy(&c[i], &x, 4); }
        return;
    case 31: case 32:
        for (i = 0; i < e->nc; i++) c[i] = s_vx_half[rd32(at + 4 * (i >> 1)) >> (16 * (i & 1)) & 0xffffu];
        return;
    case 25: case 26:
        for (i = 0; i < e->nc; i++) {
            x = rd32(at + 4 * (i >> 1)) >> (16 * (i & 1)) & 0xffffu;
            c[i] = (e->t & 1u) ? (float)(short)x : (float)x;
            if (!(e->t & 2u)) c[i] = (e->t & 1u) ? (c[i] < -32767.0f ? -1.0f : c[i] / 32767.0f) : c[i] / 65535.0f;
        }
        return;
    default:   /* 6 */
        x = rd32(at);
        for (i = 0; i < 4; i++) c[i] = s_vx_byte[e->t][(x >> (8 * i)) & 255u];
        return;
    }
}

/* XB_VTX_CONV (a developer switch): unset, the planned inputs are converted by xb_vconv_run (xb_vconv.c, one input over every vertex); "old", by the
 * loop below, vertex by vertex, as at d508d40c: the answer key. vtx_convert_fast's loop stays for XB_VFETCH_CHECK and XB_VTX_REUSE=1, which watch each row */
static int vtx_conv_new(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_VTX_CONV"), *f = getenv("XB_VFETCH_CHECK"); on = !(e && !strcmp(e, "old")) && !(f && f[0] == '1') && !vtx_old(); }
    return on;
}

/* XB_VTX_UNIQUE (on unless 0): an indexed draw whose every input is read by its vertex number (stream 0 at the gather's source, other streams by the
 * draw's indices, an indexed fetch by an earlier input of the same vertex or one index for all) converts each vertex it names once, not once an index
 * entry (line 75 of xb_vconv.c was 10.7 ms of the 19.8 a gameplay frame on MAGNUS, 2026-11-14): the rows of its distinct vertices in first-use order, and the
 * host draws them by an index buffer of each entry's row (xb_gpu_draw_indexed). A row there is a function of its vertex number alone, so entry i gets the
 * row of vindex[i] either way. Not taken for quad lists and fans (the host expands those from the rows), draws in order, a gathered block (an element past
 * the stride), XB_VTX_REUSE's tracked rows, or a draw whose entries are all distinct: those convert every entry, as =0 does for all (the path at 734e682e).
 * XB_VTX_CHECK rebuilds every entry's row from the rows and the remap and compares those bytes */
static int vtx_unique_on(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_VTX_UNIQUE"); on = !(e && e[0] == '0') && !vtx_old(); }
    return on;
}

static __declspec(thread) struct { u32 *ix, *uv, *map; unsigned cap_n, cap_span, nu; const u32 *at; } s_vu;   /* nu: the draw's rows (0: one an entry), at: its remap */

/* The draw's distinct vertex numbers (all in lo..hi) in s_vu.uv and each entry's row in s_vu.ix: how many, or 0 when every entry keeps a row */
static u32 vu_rows(unsigned n, u32 lo, u32 hi)
{
    u32 span = hi - lo + 1u, nu;
    if (!vtx_unique_on() || s_ix_track || !s_vindex || n <= 3u || (s_draw_prim != 4u && s_draw_prim != 6u) || hi < lo || hi - lo >= 4u * n) return 0;
    if (n > s_vu.cap_n) {
        free(s_vu.ix), free(s_vu.uv);
        s_vu.cap_n = n + n / 2u, s_vu.ix = (u32 *)malloc((size_t)s_vu.cap_n * 4u), s_vu.uv = (u32 *)malloc((size_t)s_vu.cap_n * 4u);
    }
    if (span > s_vu.cap_span) free(s_vu.map), s_vu.cap_span = span + span / 2u, s_vu.map = (u32 *)malloc((size_t)s_vu.cap_span * 4u);
    if (!s_vu.ix || !s_vu.uv || !s_vu.map) xb_stop("d3d_draw", "no memory for a draw's distinct vertices", n);
    nu = xb_vconv_unique(s_vindex, n, lo, span, s_vu.map, s_vu.uv, s_vu.ix);
    return nu < n ? nu : 0;
}

static u32 vc_slow(unsigned k, u32 index)   /* an index past the reach asked about once: the element as stream_indexed finds it */
{
    return stream_element(s_from_stream[k], index, s_from_fetch.el[k].offset, s_from_w2[k]);
}

static void vconv_planned(const VxPlan *q, unsigned n, unsigned nat, u32 p, u32 stride, float *v)
{
    XbVcEl el[32];
    unsigned k, m, b;
    memset(el, 0, sizeof el);
    for (k = 0; k < nat; k++) {
        const VxPlan *e = &q[k];
        XbVcEl *x = &el[k];
        u32 s = s_from_index[k];
        x->nc = e->nc, x->t = e->t, x->k = k;
        x->kind = e->fmt == 31 || e->fmt == 32 ? 1u : e->fmt == 25 || e->fmt == 26 ? 2u : e->fmt == 6 ? 3u : 0u;
        if (e->src == 2) {
            x->mode = 2, x->round = (s_from_w1[k] >> 15) & 1u, x->reach = s_ix_reach[k], x->ibase = s_ix_base[k] + e->off, x->isz = e->sz;
            x->isrc = (s & 0x100u) ? nat : s - 1u, x->icomp = (s & 0x100u) ? 0u : s_from_icomp[k];
            x->ix = (s & 0x100u) ? (float)(s & 1u) : 0.0f;   /* an input not converted yet read as the zeroed buffer's 0 */
            if (x->isrc >= k) x->isrc = nat, x->icomp = 0;
        } else {
            u32 step = e->src == 1 ? e->sz : stride, base = (e->src == 0 ? p : e->base) + e->off;
            x->step = step;
            if (e->src == 0) x->mode = 0, x->base = base;
            else if (s_vindex) x->mode = 1, x->base = base;
            else x->mode = 0, x->base = base + s_vfirst * step;
        }
        for (m = 0; m < 4; m++) {
            u32 sel = e->sel[m];
            int lane = sel < 4 && (x->kind != 0 || sel < e->nc);   /* a component read from the element */
            for (b = 0; b < 4; b++) x->mask[4 * m + b] = lane ? (u8)(x->kind == 0 ? 4 * sel + 3 - b : 4 * sel + b) : 0x80u;
            x->one[m] = (sel == 5 || (sel == 3 && !lane)) ? 0x3f800000u : 0u;   /* 1.0: select 5, or the fourth component a format leaves out */
            x->absent[m] = sel == 5 || sel == 3 ? 0x3f800000u : 0u;               /* an absent element is (0, 0, 0, 1) */
        }
    }
    if (t_gp_el) {   /* XB_GPU_PAL (xb_d3d_gpal.h): the plan, and with t_gp_plan nothing converted */
        memcpy(t_gp_el, el, (size_t)nat * sizeof *el);
        if (t_gp_plan) return;
    }
    if (s_vindex && s_lazy.vok && nat) {
        for (k = 0; k < nat && el[k].mode != 0; k++) {}
        if (k == nat) {   /* every input by the vertex number (mode 1), or an indexed fetch from those (mode 2) */
            u32 nu = vu_rows(n, s_lazy.vlo, s_lazy.vhi);
            if (nu) {
                vkeep_run(el, nat, nu, s_vu.uv, v, s_vx_half, (const float (*)[256])s_vx_byte, vc_slow);
                s_vu.nu = nu, s_vu.at = s_vu.ix;
                return;
            }
        }
    }
    vkeep_run(el, nat, n, s_vindex, v, s_vx_half, (const float (*)[256])s_vx_byte, vc_slow);
}

static int vtx_convert_fast(unsigned n, unsigned nat, u32 p, u32 stride, float *v)
{
    VxPlan q[32];
    unsigned i, k, m, have_span = 0, direct = s_lazy.n != 0 && s_vindex && s_lazy.stride == stride;
    u32 lo = ~0u, hi = 0;
    if (nat > 32) return 0;
    InitOnceExecuteOnce(&s_vx_once, vx_tables, 0, 0);
    for (k = 0; k < nat; k++) {
        VxPlan *e = &q[k];
        u32 w1 = s_from_w1[k], rb;
        unsigned long long a0, a1;
        if ((w1 >> 24) & 63u) goto old;   /* the old loop scales decoded components before applying patched selects */
        e->fmt = (w1 >> 16) & 63u, e->t = ((w1 >> 12) & 1u) | ((w1 >> 13) & 1u) << 1, e->off = s_from_fetch.el[k].offset, e->sz = (s_from_w2[k] & 255u) * 4u;
        switch (e->fmt) {
        case 36: e->nc = 1, rb = 4; break;
        case 37: e->nc = 2, rb = 8; break;
        case 38: e->nc = 4, rb = 16; break;
        case 57: e->nc = 3, rb = 12; break;
        case 31: e->nc = 2, rb = 4; break;
        case 32: e->nc = 4, rb = 8; break;
        case 25: e->nc = 2, rb = 4; break;
        case 26: e->nc = 4, rb = 8; break;
        case 6: e->nc = 4, rb = 4; break;
        default: goto old;   /* no case: the old loop stops with its message */
        }
        for (m = 0; m < 4; m++) e->sel[m] = (w1 >> (3 * m)) & 7u;
        if (!s_from_stream[k]) {
            e->src = 0;
            if (e->off + rb > stride) direct = 0;   /* reads into the next gathered vertex: only the gathered block has those bytes */
            continue;
        }
        e->base = s_fetch_dev ? rd32(s_fetch_dev + XB_VERTEX_FETCH(s_from_stream[k])) & 0x1ffffffcu : 0;
        if (!e->base) goto old;   /* no fetch constant: the old loop, which logs it */
        e->base |= 0x20000000u;
        if (s_from_index[k]) {
            u32 s = s_from_index[k], f = (s & 0x100u) ? 0u : (s_from_w1[s - 1u] >> 16) & 63u;
            u32 reach = (s & 0x100u) ? (s & 1u) + 1u : f == 6 ? 256u : (f == 25 || f == 26) ? 65536u : 0u;
            e->src = 2;
            a0 = (unsigned long long)e->base + e->off, a1 = a0 + (unsigned long long)(reach ? reach - 1u : 0u) * e->sz + 16u;
            if (reach && a1 <= 0x100000000ull && a1 - a0 <= 0x4000000u && guest_readable((u32)a0, (u32)(a1 - a0))) s_ix_reach[k] = reach, s_ix_base[k] = e->base;
            continue;
        }
        e->src = 1;
        if (!have_span) {   /* the draw's lowest and highest vertex number, once */
            have_span = 1;
            if (!s_vindex && s_vfirst + (n - 1u) >= s_vfirst) lo = s_vfirst, hi = s_vfirst + (n - 1u);
            else if (s_vindex && s_lazy.vok) lo = s_lazy.vlo, hi = s_lazy.vhi;
            else
                for (i = 0; i < n; i++) {
                    u32 vi = s_vindex ? s_vindex[i] : s_vfirst + i;
                    if (vi < lo) lo = vi;
                    if (vi > hi) hi = vi;
                }
        }
        a0 = (unsigned long long)e->base + (unsigned long long)lo * e->sz + e->off, a1 = (unsigned long long)e->base + (unsigned long long)hi * e->sz + e->off + 16u;
        if (lo > hi || a1 > 0x100000000ull || a1 - a0 > 0x4000000u || !guest_readable((u32)a0, (u32)(a1 - a0))) goto old;   /* one element not committed: the old loop logs it */
    }
    if (direct) {
        for (k = 0; k < nat; k++)
            if (q[k].src == 0) q[k].src = 3, q[k].base = s_lazy.vb;
    } else if (s_lazy.n && !t_gp_plan) lazy_gather();   /* XB_GPU_PAL's plan alone reads no row */
    if (vtx_conv_new() && !s_ix_track) vconv_planned(q, n, nat, p, stride, v);   /* one input over every vertex (xb_vconv.c) */
    else for (i = 0; i < n; i++) {
        u32 vi = s_vindex ? s_vindex[i] : s_vfirst + i;
        for (k = 0; k < nat; k++) {
            const VxPlan *e = &q[k];
            float *o = v + ((size_t)i * nat + k) * 4, f[4];
            u32 at = e->src == 0 ? p + i * stride + e->off : e->src == 3 ? e->base + vi * stride + e->off : e->src == 1 ? e->base + vi * e->sz + e->off
                   : stream_indexed(k, v + (size_t)i * nat * 4, i);
            if (!at) f[0] = f[1] = f[2] = 0.0f, f[3] = 1.0f;
            else vx_decode(e, at, f);
            for (m = 0; m < 4; m++) o[m] = e->sel[m] < 4 ? f[e->sel[m]] : e->sel[m] == 5 ? 1.0f : 0.0f;
        }
    }
    memset(s_ix_reach, 0, sizeof s_ix_reach);
    return 1;
old:
    memset(s_ix_reach, 0, sizeof s_ix_reach);
    return 0;
}
#ifndef __clang__
#pragma optimize("", on)
#endif

#include "xb_d3d_vconv_cache.h"
