/* xb_d3d.c, GPU bone palettes (xb_vpal.h; one translation unit with it, before the draw cache): which draws read their palette fetches on the GPU, the
 * fetches compacted to the primary inputs for the key, the conversion and the vertex cache, and the rows each palette needs.
 * A draw goes the GPU way when its shader has a variant, the game's patched selects write the lanes the variant was made from, the same fetches are
 * indexed by the same fetch and component (vfetch_index_sources), and each palette fetch reads four 32-bit floats with no exponent adjust at an 8-bit
 * index or a constant one. Not under the frame capture, XB_DRAW_AB, for memory export or rectangles, nor under 128 entries (the projection tests that
 * read a draw's inputs look only at draws of 3 to 112). Any other draw converts as before.
 * While it is drawn s_from_* hold only its primary fetches, renumbered: the key, the conversion and the vertex cache then never see a palette.
 * vpal_end puts every fetch back.
 * The rows a slot needs: one past the highest index its mesh holds, found once a kept mesh (by its key and shader) from the converted rows, rounded or
 * floored as the fetch says (xb_vconv.c vc_indexed).
 * XB_GPU_SKIN_CHECK=1: in every 60th frame the first 8 palette draws are converted again whole by the old loop and each primary input and palette
 * fetch compared, bit for bit, with what the variant reads (the rows, the selects, the absent row); logged as "vpal check" */
#include "xb_vpal.h"
#ifdef XB_VPAL

int xb_gpu_skin_check(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_GPU_SKIN_CHECK"); on = e && e[0] == '1'; }
    return on;
}

static int gpu_skin_on(void)
{
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("XB_GPU_SKIN"), *ab = getenv("XB_DRAW_AB");
        on = !(e && e[0] == '0') && !vtx_old() && !(ab && *ab && *ab != '0');
        port_log("gpu skinning (XB_GPU_SKIN) %s: %u shaders read their bone palettes on the host GPU\n", on ? "on" : "off", on ? xb_vpal_count : 0u);
    }
    return on;
}

static const XbVpalInfo *vpal_find(u32 addr)
{
    static const XbVpalInfo *last;
    unsigned lo = 0, hi = xb_vpal_count;
    if (last && last->addr == addr) return last;
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        if (xb_vpal_table[mid].addr == addr) return last = &xb_vpal_table[mid];
        if (xb_vpal_table[mid].addr < addr) lo = mid + 1;
        else hi = mid;
    }
    return 0;
}

static struct { XbDecl d; u32 w1[32], w2[32], stream[32], index[32], icomp[32]; } s_vp_full;   /* every fetch, while the draw has them compacted */
static const XbVpalInfo *s_vp_info;
static XbVpalDraw s_vp_draw;
static u8 s_vp_src[XB_VPAL_SLOTS];   /* each slot's index input among the primary ones */
static struct { LONG64 gpu, novar, sel, fmt, mem, clamp; unsigned window; } s_vpc = {0, 0, 0, 0, 0, 0, ~0u};
static u32 s_vp_comm[XB_VPAL_SLOTS];   /* each slot's rows wholly in committed memory */

/* The rows of a palette stream that are wholly committed from its first on: each row's element (sz bytes) and its fetch (16 bytes at off). 0: none */
static u32 vpal_comm_rows(u32 base, u32 off, u32 reach, u32 sz)
{
    u32 a = base | 0x20000000u, ext = sz > off + 16u ? sz : off + 16u, len;
    if (guest_readable(a, (reach - 1u) * sz + ext)) return reach;
    if (!sz) return 0;
    len = xb_mem_readable_len(a, (reach - 1u) * sz + ext);
    return len < ext ? 0u : (len - ext) / sz + 1u;
}
static struct { u32 addr; LONG64 n; } s_vpn[8];   /* the window's shaders with no variant, by draws (the first 8 seen) */

static void vpal_novar(u32 addr)
{
    unsigned i;
    for (i = 0; i < 8u && s_vpn[i].addr && s_vpn[i].addr != addr; i++) {}
    if (i < 8u) s_vpn[i].addr = addr, s_vpn[i].n++;
}

static void vpal_compact(const XbVpalInfo *f)
{
    unsigned j;
    for (j = 0; j < f->n_prim; j++) {
        unsigned k = f->prim_k[j];
        s_from_fetch.el[j] = s_vp_full.d.el[k];
        s_from_w1[j] = s_vp_full.w1[k], s_from_w2[j] = s_vp_full.w2[k], s_from_stream[j] = s_vp_full.stream[k];
        s_from_index[j] = 0, s_from_icomp[j] = 0;
    }
    s_from_fetch.n = f->n_prim;
}

static void vpal_restore(void)
{
    s_from_fetch = s_vp_full.d;
    memcpy(s_from_w1, s_vp_full.w1, sizeof s_from_w1), memcpy(s_from_w2, s_vp_full.w2, sizeof s_from_w2), memcpy(s_from_stream, s_vp_full.stream, sizeof s_from_stream);
    memcpy(s_from_index, s_vp_full.index, sizeof s_from_index), memcpy(s_from_icomp, s_vp_full.icomp, sizeof s_from_icomp);
}

static void vpal_counts(void)
{
    int say = vtx_stats_on() || xb_gpu_skin_check();   /* XB_VTX_STATS=1 */
    if (s_frame / 300u == s_vpc.window) return;
    if (say && s_vpc.window != ~0u)
        port_log("vpal draws frames %u-%u: %lld skinned draws on the GPU palettes; on the CPU: %lld no variant, %lld selects not the variant's, %lld not four floats, %lld rows not committed; %lld slots clamped to their committed rows\n",
                 s_vpc.window * 300u, s_frame - 1u, (long long)s_vpc.gpu, (long long)s_vpc.novar, (long long)s_vpc.sel, (long long)s_vpc.fmt, (long long)s_vpc.mem, (long long)s_vpc.clamp);
    if (say && s_vpc.window != ~0u && s_vpn[0].addr)
        port_log("vpal no variant: %08x %lld, %08x %lld, %08x %lld, %08x %lld, %08x %lld, %08x %lld, %08x %lld, %08x %lld\n", s_vpn[0].addr, (long long)s_vpn[0].n, s_vpn[1].addr,
                 (long long)s_vpn[1].n, s_vpn[2].addr, (long long)s_vpn[2].n, s_vpn[3].addr, (long long)s_vpn[3].n, s_vpn[4].addr, (long long)s_vpn[4].n, s_vpn[5].addr,
                 (long long)s_vpn[5].n, s_vpn[6].addr, (long long)s_vpn[6].n, s_vpn[7].addr, (long long)s_vpn[7].n);
    memset(s_vpn, 0, sizeof s_vpn);
    s_vpc.gpu = s_vpc.novar = s_vpc.sel = s_vpc.fmt = s_vpc.mem = s_vpc.clamp = 0, s_vpc.window = s_frame / 300u;
}

/* The variant when the draw reads its palettes on the GPU; then the fetches are compacted and *nat is the primary inputs' count */
static const XbVpalInfo *vpal_begin(const XbShader *vs, const XbDecl *d, unsigned prim, unsigned n, unsigned *nat)
{
    const XbVpalInfo *f;
    unsigned k, p, j, l;
    s_vp_info = 0;
    if (d != &s_from_fetch || !gpu_skin_on() || prim == 8 || n < 128u || !vs || vs->memexport || g_fcap_on) return 0;
    for (k = 0; k < vs->n_inputs && k < 32 && !s_from_index[k]; k++) {}
    if (k >= vs->n_inputs || k >= 32) return 0;
    vpal_counts();
    if ((f = vpal_find(vs->addr)) == 0 || f->n_in != vs->n_inputs || f->n_in > d->n) { s_vpc.novar++, vpal_novar(vs->addr); return 0; }
    for (k = 0; k < f->n_in; k++) {   /* the lanes each fetch writes, as the variant's text writes them */
        u32 m = 0;
        for (l = 0; l < 4; l++) m |= (((s_from_w1[k] >> (3 * l)) & 7u) != 7u) << l;
        if (m != f->mask[k]) { s_vpc.sel++; return 0; }
    }
    for (j = 0; j < f->n_prim; j++)
        if (s_from_index[f->prim_k[j]]) { s_vpc.sel++; return 0; }
    for (p = 0; p < f->n_vpal; p++) {
        u32 s, w1, base, reach, fs, sz, off;
        k = f->vpal_k[p], s = s_from_index[k], w1 = s_from_w1[k];
        if (!s || ((s & 0x100u) ? (((s_from_w1[f->src_m[p]] >> (3 * f->src_c[p])) & 7u) | 1u) != 5u : s - 1u != f->src_m[p] || s_from_icomp[k] != f->src_c[p])) { s_vpc.sel++; return 0; }
        if (((w1 >> 16) & 63u) != 38u || ((w1 >> 24) & 63u) || !s_from_stream[k]) { s_vpc.fmt++; return 0; }
        base = s_fetch_dev ? rd32(s_fetch_dev + XB_VERTEX_FETCH(s_from_stream[k])) & 0x1ffffffcu : 0;
        fs = (s & 0x100u) ? 0u : (s_from_w1[s - 1u] >> 16) & 63u;
        reach = (s & 0x100u) ? (s & 1u) + 1u : fs == 6 && !((s_from_w1[s - 1u] >> 24) & 63u) ? 256u : 0u;
        if (!reach) { s_vpc.fmt++; return 0; }   /* a 16-bit index reaches 65,536 rows, one more than a descriptor counts */
        sz = (s_from_w2[k] & 255u) * 4u, off = d->el[k].offset;
        if (!base || (unsigned long long)(reach - 1u) * sz + off + 16u > 0x1000000u || (unsigned long long)(reach - 1u) * sz + sz > 0x1000000u
            || (s_vp_comm[p] = vpal_comm_rows(base, off, reach, sz)) == 0) { s_vpc.mem++; return 0; }
        s_vp_draw.s[p].base = base | 0x20000000u, s_vp_draw.s[p].sz = sz, s_vp_draw.s[p].off = off, s_vp_draw.s[p].lim = 0;
        s_vp_draw.s[p].sel = (w1 & 0xfffu) | ((w1 >> 15) & 1u) << 12;
        for (j = 0; j < f->n_prim && f->prim_k[j] != f->src_m[p]; j++) {}
        if (j == f->n_prim) { s_vpc.sel++; return 0; }
        s_vp_src[p] = (u8)j;
    }
    s_vp_full.d = s_from_fetch;
    memcpy(s_vp_full.w1, s_from_w1, sizeof s_from_w1), memcpy(s_vp_full.w2, s_from_w2, sizeof s_from_w2), memcpy(s_vp_full.stream, s_from_stream, sizeof s_from_stream);
    memcpy(s_vp_full.index, s_from_index, sizeof s_from_index), memcpy(s_vp_full.icomp, s_from_icomp, sizeof s_from_icomp);
    vpal_compact(f);
    s_vp_draw.info = f, s_vp_draw.n = f->n_vpal, s_vp_info = f, s_vpc.gpu++;
    *nat = f->n_prim;
    return f;
}

/* Each slot's rows: one past the highest index its input holds in rows (rows of n_prim float4s), as the fetch rounds it. A mesh's key does not name its
 * shader (XB_KEY_SHARE), and two shaders may read other inputs of one mesh, so the shader and the slots' rounding are in this table's key */
#define VPAL_LIM_SLOTS 8192u
static struct { unsigned long long key; u16 lim[XB_VPAL_SLOTS]; } s_vp_lim[VPAL_LIM_SLOTS];

static void vpal_limits(unsigned long long key, const float *v, unsigned rows)
{
    const XbVpalInfo *f = s_vp_info;
    unsigned p, q, i, at, rounds = 0;
    for (p = 0; p < f->n_vpal; p++) rounds |= ((s_vp_draw.s[p].sel >> 12) & 1u) << p;
    if (key) key = vc_mix(key, (unsigned long long)f->addr << 32 | rounds) | 1u;
    at = (unsigned)(key >> 40) & (VPAL_LIM_SLOTS - 1u);
    if (key && s_vp_lim[at].key == key) {
        for (p = 0; p < f->n_vpal; p++) s_vp_draw.s[p].lim = s_vp_lim[at].lim[p];
        return;
    }
    for (p = 0; p < f->n_vpal; p++) {
        u32 src = s_vp_src[p], c = f->src_c[p], round = (rounds >> p) & 1u, lim = 0;
        for (q = 0; q < p && !(s_vp_src[q] == src && f->src_c[q] == c && ((rounds >> q) & 1u) == round); q++) {}
        if (q < p) { s_vp_draw.s[p].lim = s_vp_draw.s[q].lim; continue; }
        for (i = 0; i < rows; i++) {
            float x = v[((size_t)i * f->n_prim + src) * 4u + c];
            if (round) x = x + 0.5f;
            if (x >= 0.0f && x < 16777216.0f && (u32)x >= lim) lim = (u32)x + 1u;
        }
        s_vp_draw.s[p].lim = lim;
    }
    if (!key) return;
    s_vp_lim[at].key = key;
    for (p = 0; p < f->n_vpal; p++) s_vp_lim[at].lim[p] = (u16)s_vp_draw.s[p].lim;
}

/* What the variant reads for slot p at the vertex whose primary row is row (xb_vfetch_pal in tools/shader_vpal.py), for the check */
static void vpal_emulate(unsigned p, const float *row, u32 out[4])
{
    const XbVpalInfo *f = s_vp_info;
    u32 sel = s_vp_draw.s[p].sel, lim = s_vp_draw.s[p].lim, c[4] = {0u, 0u, 0u, 0x3f800000u}, m, q;
    float x = row[s_vp_src[p] * 4u + f->src_c[p]];
    if (sel & 0x1000u) x = x + 0.5f;
    if (x >= 0.0f && x < (float)lim)
        for (m = 0; m < 4; m++) c[m] = rd32(s_vp_draw.s[p].base + (u32)x * s_vp_draw.s[p].sz + s_vp_draw.s[p].off + 4u * m);
    for (m = 0; m < 4; m++) q = (sel >> (3 * m)) & 7u, out[m] = q < 4 ? c[q] : q == 5 ? 0x3f800000u : 0u;
}

static void vpal_check(unsigned n, u32 p, u32 stride, const float *v)
{
    static unsigned frame = ~0u, done;
    static LONG64 draws, vals, bad;
    const XbVpalInfo *f = s_vp_info;
    unsigned i, j;
    float *ref;
    if (!xb_gpu_skin_check() || s_frame % 60u) return;
    if (frame != s_frame) frame = s_frame, done = 0;
    if (done++ >= 8 || (ref = (float *)calloc((size_t)n * f->n_in * 4u, sizeof(float))) == 0) return;
    vpal_restore();
    if (s_lazy.n) lazy_gather();
    vtx_convert_old(&s_from_fetch, n, f->n_in, p, stride, ref);
    vpal_compact(f);
    for (i = 0; i < n; i++) {
        const float *row = v + (size_t)(s_vu.nu ? s_vu.at[i] : i) * f->n_prim * 4u;
        const u32 *r = (const u32 *)(ref + (size_t)i * f->n_in * 4u);
        u32 e[4];
        for (j = 0; j < f->n_prim; j++, vals++) bad += memcmp(row + 4u * j, r + 4u * f->prim_k[j], 16) != 0;
        for (j = 0; j < f->n_vpal; j++, vals++) vpal_emulate(j, row, e), bad += memcmp(e, r + 4u * f->vpal_k[j], 16) != 0;
    }
    free(ref);
    draws++;
    if (done == 8 || bad) port_log("vpal check frame %u: %lld draws, %lld inputs compared with the old loop, %lld differ (last shader %08x, %u vertices)\n", s_frame, (long long)draws, (long long)vals, (long long)bad, f->addr, n);
}

/* After the conversion or the cache's rows: the slots' rows, the check, and the palettes handed to the next host draw */
static void vpal_ready(unsigned long long key, unsigned n, u32 p, u32 stride, const float *v)
{
    unsigned q;
    vpal_limits(key, v, s_vu.nu ? s_vu.nu : n);
    for (q = 0; q < s_vp_draw.n; q++)   /* rows past the committed ones read the absent row */
        if (s_vp_draw.s[q].lim > s_vp_comm[q]) s_vp_draw.s[q].lim = s_vp_comm[q], s_vpc.clamp++;
    vpal_check(n, p, stride, v);
    xb_gpu_vpal_set(&s_vp_draw);
}

static void vpal_end(void)
{
    xb_gpu_vpal_set(0);
    vpal_restore();
    s_vp_info = 0;
}
#else
#define xb_gpu_skin_check() 0
static const XbVpalInfo *s_vp_info;
static const XbVpalInfo *vpal_begin(const XbShader *vs, const XbDecl *d, unsigned prim, unsigned n, unsigned *nat) { (void)vs, (void)d, (void)prim, (void)n, (void)nat; return 0; }
static void vpal_compact(const XbVpalInfo *f) { (void)f; }
static void vpal_restore(void) {}
static void vpal_ready(unsigned long long key, unsigned n, u32 p, u32 stride, const float *v) { (void)key, (void)n, (void)p, (void)stride, (void)v; }
static void vpal_end(void) {}
#endif
