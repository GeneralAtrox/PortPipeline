/* xb_gpu.c, GPU bone palettes (xb_vpal.h; one translation unit with it, included before gpu_draw): the variant shaders' host objects, the palettes in
 * one 16 MB ring of float4 rows (t19) and each draw's descriptors (b5).
 * A palette is staged as whole elements: rows 0 .. lim - 1 of its stream, each 16-byte row byte-swapped into a float4 as the console reads it (format
 * 38, four 32-bit floats; xb_d3d_vpal.h takes no other), then one element of (0,0,0,1) rows that an index outside the rows reads, as the CPU's absent
 * element. The fetches of one stream at offsets 0, 16 and 32 of a 48-byte bone share the upload; a fetch at another offset or stride stages its own
 * 16-byte rows. A palette staged since the ring last wrapped whose guest bytes are the same is not staged again: a character drawn in its depth, shadow
 * and lit passes goes up once. Its bytes are known the same by the pages' write generations, else compared with a copy, so a palette rewritten in place
 * between two draws is staged again for the second. The rows are staged from that copy: what the memo holds is what the GPU reads.
 * The ring is mapped with no-overwrite and discarded only when it wraps; a device that cannot map a shader-read buffer so discards it for each draw */
#ifdef XB_VPAL
#include <tmmintrin.h>
#include "xb_vpal.h"
#define VPAL_RING_VECS (1u << 20)
#define VPAL_MEMO 512u   /* 128 sets of 4 */
#define VPAL_WAYS 4u
static ID3D11Buffer *s_vp_ring, *s_vp_cb;
static ID3D11ShaderResourceView *s_vp_srv;
static UINT s_vp_at = VPAL_RING_VECS;
static unsigned s_vp_epoch = 1, s_vp_tick;
static int s_vp_on, s_vp_nooverwrite = -1;
static XbVpalDraw s_vpd;
static HostShader *s_vp_host;
static struct { u32 addr, sz, vpr, lim, vec, epoch, span, use; u64 wg; unsigned char *copy; size_t cap; } s_vpm[VPAL_MEMO];
static LONG64 s_vp_draws, s_vp_up_bytes, s_vp_up_n, s_vp_memo_hits, s_vp_wg_hits, s_vp_wg_bad;
static u32 s_b5_last[XB_VPAL_SLOTS * 4], s_b5_first;
static unsigned s_b5_gen;

/* XB_VPAL_WGEN (on by default; =0 every memo hit compares the guest bytes): a staged palette whose pages have no write since its copy
 * (xb_mem_write_gen) is taken without comparing its bytes. XB_VPAL_WGEN=check compares them anyway and logs any it would have taken wrongly */
static int vpal_wgen(void)
{
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("XB_VPAL_WGEN");
        on = !e ? 1 : e[0] == '0' ? 0 : e[0] == 'c' ? 2 : 1;
        port_log("d3d palettes: memo taken by write generation (XB_VPAL_WGEN) %s\n", on == 2 ? "checked against the bytes" : on ? "on" : "off");
    }
    return on;
}

static u32 vpal_set(u32 addr, u32 sz, u32 vpr)   /* the first way of the set (addr, sz, vpr) falls in */
{
    u32 h = addr * 0x9e3779b1u ^ sz * 0x85ebca6bu ^ vpr * 0xc2b2ae35u;
    return ((h >> 16) & (VPAL_MEMO / VPAL_WAYS - 1u)) * VPAL_WAYS;
}

/* Whether way i's copy still holds the guest bytes at addr: by write generation, else by comparing them */
static int vpal_same(u32 i, u32 addr, u32 span)
{
    int on = vpal_wgen(), same;
    if (on && s_vpm[i].wg != ~0ull) {
        u64 now, top = xb_mem_write_gen(addr, span, &now);
        if (top != ~0ull && top <= s_vpm[i].wg) {
            s_vp_wg_hits++;
            if (on != 2) return 1;
            same = !memcmp(tc_base + addr, s_vpm[i].copy, span);
            if (!same && !s_vp_wg_bad++) port_log("vpal memo check (XB_VPAL_WGEN=check): a palette at %08x + %x taken by write generation differs from its copy\n", addr, span);
            return same;
        }
    }
    same = !memcmp(tc_base + addr, s_vpm[i].copy, span);
    if (same && on && span) {   /* the bytes are the same: the copy is good as of now */
        u64 now;
        if (xb_mem_write_gen(addr, span, &now) != ~0ull) s_vpm[i].wg = now;
    }
    return same;
}

/* lim rows of vpr float4s from every sz bytes, each 32-bit word byte-swapped (the console's big-endian floats), at o; returns the end */
static u32 *vpal_stage(u32 *o, const unsigned char *from, u32 sz, u32 vpr, u32 lim)
{
    const __m128i swap = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    u32 i, w;
    for (i = 0; i < lim; i++) {
        const unsigned char *s = from + (size_t)i * sz;
        for (w = 0; w < vpr; w++, o += 4)
            _mm_storeu_si128((__m128i *)o, _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(s + 16u * w)), swap));
    }
    return o;
}

void xb_gpu_vpal_set(const XbVpalDraw *d)
{
    if (d) s_vpd = *d;
    s_vp_on = d != 0;
}

/* The variant's host vertex shader, made at its first draw from the build's bytecode (vpal_dxbc.obj), with the original row's constant use */
static HostShader *vpal_host(const XbShader *orig)
{
    const XbVpalInfo *f = s_vpd.info;
    HostShader *h;
    if (!s_vp_host && (s_vp_host = (HostShader *)calloc(xb_vpal_count, sizeof *s_vp_host)) == 0) xb_stop("d3d_host", "no memory for the palette shaders", xb_vpal_count);
    h = &s_vp_host[f - xb_vpal_table];
    if (h->vs) return h;
    u64 began = hitch_begin();
    h->addr = orig->addr, h->registers = 256, h->vertex_texture = orig->vertex_texture;
    if (orig->cgrp_ok)
        while (h->registers > 16 && !(orig->cgrp >> ((h->registers - 16) / 4))) h->registers -= 16;
    if (f->code_len) h->vs_bytes = xb_vpal_dxbc + f->code_off, h->vs_len = f->code_len;
    else {
        h->vs_code = compile(f->hlsl, "vs_5_0", "palette vertex shader");
        h->vs_bytes = ID3D10Blob_GetBufferPointer(h->vs_code), h->vs_len = ID3D10Blob_GetBufferSize(h->vs_code);
    }
    if (FAILED(ID3D11Device_CreateVertexShader(s_dev, h->vs_bytes, h->vs_len, 0, &h->vs))) xb_stop("d3d_host", "cannot make a palette vertex shader", f->addr);
    hitch_end(HT_SHADER, began);
    port_log("d3d host: palette shader %08x made (%u inputs of %u, %u palette fetches)\n", f->addr, f->n_prim, f->n_in, f->n_vpal);
    return h;
}

static int vpal_ring(void)
{
    D3D11_BUFFER_DESC d;
    D3D11_SHADER_RESOURCE_VIEW_DESC v;
    D3D11_FEATURE_DATA_D3D11_OPTIONS o;
    if (s_vp_ring) return 1;
    memset(&d, 0, sizeof d), memset(&v, 0, sizeof v), memset(&o, 0, sizeof o);
    d.ByteWidth = VPAL_RING_VECS * 16u, d.Usage = D3D11_USAGE_DYNAMIC, d.BindFlags = D3D11_BIND_SHADER_RESOURCE, d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    v.Format = DXGI_FORMAT_R32G32B32A32_FLOAT, v.ViewDimension = D3D11_SRV_DIMENSION_BUFFER, v.Buffer.NumElements = VPAL_RING_VECS;
    if (FAILED(ID3D11Device_CreateBuffer(s_dev, &d, 0, &s_vp_ring)) || FAILED(ID3D11Device_CreateShaderResourceView(s_dev, (ID3D11Resource *)s_vp_ring, &v, &s_vp_srv))) return 0;
    d.ByteWidth = 256u, d.Usage = D3D11_USAGE_DEFAULT, d.BindFlags = D3D11_BIND_CONSTANT_BUFFER, d.CPUAccessFlags = 0;
    if (FAILED(ID3D11Device_CreateBuffer(s_dev, &d, 0, &s_vp_cb))) return 0;
    s_vp_nooverwrite = SUCCEEDED(ID3D11Device_CheckFeatureSupport(s_dev, D3D11_FEATURE_D3D11_OPTIONS, &o, sizeof o)) && o.MapNoOverwriteOnDynamicBufferSRV;
    port_log("d3d palettes: %u MB ring of float4 rows at t19, descriptors at b5, %s\n", VPAL_RING_VECS >> 16, s_vp_nooverwrite ? "mapped with no-overwrite" : "discarded each draw (no no-overwrite maps of shader-read buffers)");
    return 1;
}

/* A staged palette with the same guest bytes, or -1: rows from addr every sz bytes, vpr float4s a row, at least lim rows */
static int vpal_memo_find(u32 addr, u32 sz, u32 vpr, u32 lim)
{
    u32 i = vpal_set(addr, sz, vpr), e = i + VPAL_WAYS;
    for (; i < e; i++)
        if (s_vpm[i].epoch == s_vp_epoch && s_vpm[i].addr == addr && s_vpm[i].sz == sz && s_vpm[i].vpr == vpr && s_vpm[i].lim >= lim) {
            u32 span = lim ? (lim - 1u) * sz + vpr * 16u : 0u;
            if (!span || vpal_same(i, addr, span)) return (int)i;
        }
    return -1;
}

/* The palette's guest bytes copied into the memo as staged at vec; where they are to be staged from: the copy, or guest memory with no room for one */
static const unsigned char *vpal_memo_keep(u32 addr, u32 sz, u32 vpr, u32 lim, u32 vec)
{
    u32 span = lim ? (lim - 1u) * sz + vpr * 16u : 0u, i = vpal_set(addr, sz, vpr), e = i + VPAL_WAYS, at = i;
    u64 now = ~0ull;
    for (; i < e; i++) {   /* a way from before the ring's last wrap, else the set's least recently used */
        if (s_vpm[i].epoch != s_vp_epoch) { at = i; break; }
        if (s_vpm[i].use < s_vpm[at].use) at = i;
    }
    if (span && vpal_wgen() && xb_mem_write_gen(addr, span, &now) == ~0ull) now = ~0ull;   /* the generation the copy is as of */
    s_vpm[at].epoch = 0;
    if (span > s_vpm[at].cap) {
        free(s_vpm[at].copy);
        s_vpm[at].cap = span < 4096u ? 4096u : span;
        if ((s_vpm[at].copy = (unsigned char *)malloc(s_vpm[at].cap)) == 0) { s_vpm[at].cap = 0; return tc_base + addr; }
    }
    if (span) memcpy(s_vpm[at].copy, tc_base + addr, span);
    s_vpm[at].addr = addr, s_vpm[at].sz = sz, s_vpm[at].vpr = vpr, s_vpm[at].lim = lim, s_vpm[at].vec = vec, s_vpm[at].span = span;
    s_vpm[at].epoch = s_vp_epoch, s_vpm[at].use = ++s_vp_tick, s_vpm[at].wg = now;
    return s_vpm[at].copy;
}

/* The draw's palettes staged and its descriptors and ring bound (after draw_bind). 0: not staged, the draw is left */
static int vpal_bind(void)
{
    struct { u32 addr, sz, vpr, lim, vec; int memo; } g[XB_VPAL_SLOTS];
    u32 desc[XB_VPAL_SLOTS * 4], slot_g[XB_VPAL_SLOTS], slot_off[XB_VPAL_SLOTS], need = 0, ng = 0, p, j, w;
    int sf = set_filter_on();   /* b5 and t19 go through the filter: whatever clears it clears its record of them */
    D3D11_MAPPED_SUBRESOURCE m;
    if (!vpal_ring()) return 0;
    for (p = 0; p < s_vpd.n; p++) {   /* the slots' uploads: a stream's whole elements, or a fetch's own rows */
        u32 sz = s_vpd.s[p].sz, off = s_vpd.s[p].off, whole = sz && !(sz & 15u) && !(off & 15u) && off + 16u <= sz;
        u32 addr = s_vpd.s[p].base + (whole ? 0u : off), vpr = whole ? sz / 16u : 1u;
        for (j = 0; j < ng && !(g[j].addr == addr && g[j].sz == sz && g[j].vpr == vpr); j++) {}
        if (j == ng) g[ng].addr = addr, g[ng].sz = sz, g[ng].vpr = vpr, g[ng].lim = 0, ng++;
        if (s_vpd.s[p].lim > g[j].lim) g[j].lim = s_vpd.s[p].lim;
        slot_g[p] = j, slot_off[p] = whole ? off / 16u : 0u;
    }
    for (j = 0; j < ng; j++) {
        g[j].memo = s_vp_nooverwrite ? vpal_memo_find(g[j].addr, g[j].sz, g[j].vpr, g[j].lim) : -1;
        if (g[j].memo >= 0) g[j].vec = s_vpm[g[j].memo].vec, g[j].lim = s_vpm[g[j].memo].lim, s_vpm[g[j].memo].use = ++s_vp_tick, s_vp_memo_hits++;
        else need += (g[j].lim + 1u) * g[j].vpr;
    }
    if (need) {
        int discard = !s_vp_nooverwrite || s_vp_at + need > VPAL_RING_VECS;
        if (need > VPAL_RING_VECS) return 0;
        if (discard) {   /* a new allocation: no earlier palette is in it, so every group of this draw is staged */
            s_vp_at = 0, s_vp_epoch++, need = 0;
            for (j = 0; j < ng; j++) g[j].memo = -1, need += (g[j].lim + 1u) * g[j].vpr;
        }
        if (FAILED(ID3D11DeviceContext_Map(s_ctx, (ID3D11Resource *)s_vp_ring, 0, discard ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &m))) return 0;
        for (j = 0; j < ng; j++) {
            u32 *o;
            if (g[j].memo >= 0) continue;
            g[j].vec = s_vp_at, o = (u32 *)m.pData + (size_t)s_vp_at * 4u;
            o = vpal_stage(o, s_vp_nooverwrite ? vpal_memo_keep(g[j].addr, g[j].sz, g[j].vpr, g[j].lim, g[j].vec) : tc_base + g[j].addr, g[j].sz, g[j].vpr, g[j].lim);
            for (w = 0; w < g[j].vpr; w++) o[0] = o[1] = o[2] = 0u, o[3] = 0x3f800000u, o += 4;
            s_vp_at += (g[j].lim + 1u) * g[j].vpr;
            s_vp_up_bytes += (LONG64)(g[j].lim + 1u) * g[j].vpr * 16, s_vp_up_n++;
        }
        ID3D11DeviceContext_Unmap(s_ctx, (ID3D11Resource *)s_vp_ring, 0);
    }
    memset(desc, 0, sizeof desc);
    for (p = 0; p < s_vpd.n; p++) {
        const u32 q = slot_g[p];
        desc[4 * p] = g[q].vec + slot_off[p], desc[4 * p + 1] = g[q].vpr, desc[4 * p + 2] = (s_vpd.s[p].sel & 0x1fffu) | g[q].lim << 16;
    }
    if (s_ring && cb_ring_on()) {   /* b5 in the constant ring (draw_bind's ring_room left room for it); the same descriptors since the ring's last wrap are not written again */
        if (s_b5_gen != s_ring_gen || memcmp(desc, s_b5_last, sizeof desc)) {
            UINT at = ring_put(desc, sizeof desc);
            if (at == ~0u || !ring_flush()) { s_b5_gen = 0; return 0; }
            s_b5_first = at / 16u, s_b5_gen = s_ring_gen, memcpy(s_b5_last, desc, sizeof desc);
        }
        bind_cb(sf, 0, 5, s_ring, s_b5_first, 16u);
    } else {
        ID3D11DeviceContext_UpdateSubresource(s_ctx, (ID3D11Resource *)s_vp_cb, 0, 0, desc, 0, 0);
        bind_cb(sf, 0, 5, s_vp_cb, 0, 0);
    }
    if (!sf || s_sf.vp_srv != s_vp_srv) ID3D11DeviceContext_VSSetShaderResources(s_ctx, 19, 1, &s_vp_srv), s_sf.vp_srv = s_vp_srv;
    s_vp_draws++;
    return 1;
}

/* Every 300 frames (at present), with XB_VTX_STATS=1 or XB_GPU_SKIN_CHECK=1: the palette draws, and the palettes staged and found staged a frame */
static void vpal_frame_log(void)
{
    static LONG64 d0, b0, n0, h0;
    static unsigned f0;
    static int say = -1;
    double f;
    if (say < 0) { const char *e = getenv("XB_VTX_STATS"); say = (e && e[0] == '1') || xb_gpu_skin_check() || vpal_wgen() == 2; }
    if (!say || s_frames - f0 < 300u) return;
    f = (double)(s_frames - f0);
    port_log("vpal frames %u-%u: %.0f palette draws a frame, %.1f palettes staged (%.1f KB) and %.1f found staged a frame (write generations: %lld accepted, %lld checked wrong)\n",
             f0, s_frames - 1u, (double)(s_vp_draws - d0) / f, (double)(s_vp_up_n - n0) / f, (double)(s_vp_up_bytes - b0) / f / 1024.0, (double)(s_vp_memo_hits - h0) / f,
             (long long)s_vp_wg_hits, (long long)s_vp_wg_bad);
    d0 = s_vp_draws, b0 = s_vp_up_bytes, n0 = s_vp_up_n, h0 = s_vp_memo_hits, f0 = s_frames;
}
#endif
