/* The GPU vertex stage's upload rings, included by xbp_d3d_gv_gpu.h. A draw maps two buffers once each: the raw ring
 * (its vertex spans, the fixed function's tables, its indices) and the constant ring (its record, then the program's
 * constants when they changed). Both only append (NO_OVERWRITE) until they are full, then start again (DISCARD).
 *
 * A contiguous span of 16 KiB or more is not copied again while its last copy is still in the raw ring's current lap
 * and the write watch (xbp_d3d_written.h) says no page of it was written since. Asking costs a system call, so shorter
 * spans are always copied: the vertex cache of 2f5e7fca asked for every span of 256 bytes up and gained nothing
 * (31d2c7ed). Anything unknown is a copy: the watch off, memory outside guest RAM, a new lap, a restored state. */
#include <emmintrin.h>
#include "xbp_d3d_written.h"
#define GV_RAW (32u << 20)
#define GV_CB (8u << 20)
#define GV_REC_SLOT ((u32)((sizeof(GvRecord) + 255u) & ~255u))
#define GV_REC_HEAD 512u /* what a program draw's shader reads of the record */
#define GV_DRAW_SLOT ((u32)((sizeof(DrawConstants) + 255u) & ~255u))
#define GV_COPY ~0u
#define GV_KEEP_MIN 16384u
#define GV_KEEPS 1024u

typedef struct GvKeep {
    const u8 *p;
    u32 bytes, at, seen, lap, proof; /* at: its byte offset in the raw ring; seen: xbp_written_gen() when it was the same */
    u32 prim, lo, hi; /* index cache only: the clean input fixes both endpoints */
} GvKeep;
static GvKeep s_gv_keep[GV_KEEPS], s_gv_indices[GV_KEEPS];
static ID3D11Buffer *s_gv_raw, *s_gv_cb, *s_ib_bound;
static ID3D11ShaderResourceView *s_gv_srv[2]; /* t8 ring, t9 table */
static u32 s_gv_raw_pos, s_gv_lap; /* lap: raised with every DISCARD of the raw ring */
static u32 s_gv_cb_pos, s_gv_rec_at, s_gv_rec_bytes, s_gv_vc_at, s_gv_vc_bound; /* vc_bound: 0 none, else vc_at + 1 */
static u32 s_gv_vc_bytes, s_draw_at;
static int s_draw_changed, s_gv_raw_index; /* raw_index: the raw ring is an index buffer too */
static f32x s_gv_vc_last[192][4];
static u64 s_gv_kept, s_gv_kept_bytes, s_gv_copied_bytes;

static int gv_buffer(UINT bytes, UINT bind, UINT misc, ID3D11Buffer **b)
{
    D3D11_BUFFER_DESC d = {0};
    d.ByteWidth = bytes, d.Usage = D3D11_USAGE_DYNAMIC, d.BindFlags = bind, d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE, d.MiscFlags = misc;
    u64 xt = xl_begin();
    HRESULT hr = ID3D11Device_CreateBuffer(g_gfx.dev, &d, NULL, b);
    xl_end(XL_BUFFER, xt);
    return SUCCEEDED(hr);
}

/* The raw ring and its view; bind adds the index buffer use where the driver takes both */
static int gv_raw_make(UINT bind)
{
    D3D11_SHADER_RESOURCE_VIEW_DESC v = {0};
    v.Format = DXGI_FORMAT_R32_TYPELESS, v.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
    v.BufferEx.NumElements = GV_RAW / 4u, v.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
    if (!gv_buffer(GV_RAW, D3D11_BIND_SHADER_RESOURCE | bind, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, &s_gv_raw)) return 0;
    if (SUCCEEDED(ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)s_gv_raw, &v, &s_gv_srv[0]))) return 1;
    ID3D11Buffer_Release(s_gv_raw);
    s_gv_raw = NULL;
    return 0;
}

static int gv_rings_make(void)
{
    s_gv_raw_index = gv_raw_make(D3D11_BIND_INDEX_BUFFER);
    return (s_gv_raw_index || gv_raw_make(0)) && gv_buffer(GV_CB, D3D11_BIND_CONSTANT_BUFFER, 0, &s_gv_cb);
}

/* A state restore replaced guest memory: both rings start again, so nothing copied before it is read after it. */
void xbp_gv_forget(void)
{
    xbp_d3d_dirty_reset();
    s_gv_raw_pos = s_gv_cb_pos = s_gv_vc_bytes = s_gv_vc_bound = 0;
    s_constants_valid = 0;
    memset(s_gv_keep, 0, sizeof s_gv_keep);
    memset(s_gv_indices, 0, sizeof s_gv_indices);
}

static GvKeep *gv_keep_slot(const u8 *p, u32 bytes)
{
    return &s_gv_keep[(((u32)((uintptr_t)p >> 4) * 2654435761u) ^ (bytes * 40503u)) % GV_KEEPS];
}

/* This span's offset in the raw ring when the copy there still equals guest memory; else GV_COPY */
static u32 gv_keep_find(const u8 *p, u32 bytes)
{
    GvKeep *e = gv_keep_slot(p, bytes);
    if (bytes < GV_KEEP_MIN || e->p != p || e->bytes != bytes || e->lap != s_gv_lap || !xbp_watch_on() ||
        xbp_static_written(p, bytes, e->seen, &e->proof)) return GV_COPY;
    e->seen = xbp_written_gen();
    s_gv_kept++, s_gv_kept_bytes += bytes;
    return e->at;
}

static void gv_keep_put(const u8 *p, u32 bytes, u32 at)
{
    s_gv_copied_bytes += bytes;
    if (bytes < GV_KEEP_MIN || !xbp_watch_on()) return;
    *gv_keep_slot(p, bytes) = (GvKeep){.p = p, .bytes = bytes, .at = at, .seen = xbp_written_gen(), .lap = s_gv_lap};
}

/* n listed elements of `bytes` bytes, stride apart in guest memory, pitch apart in the ring. The last 16 bytes of an
 * element overlap the ones before, never the next element. */
static void gv_gather(u8 *to, u32 pitch, const u8 *from, u32 stride, const u16 *list, u32 n, u32 bytes)
{
    for (u32 i = 0; i < n; i++, to += pitch) {
        const u8 *s = from + (size_t)list[i] * stride;
        u32 k = 0;
        for (; k + 16u <= bytes; k += 16u) _mm_storeu_si128((__m128i *)(to + k), _mm_loadu_si128((const __m128i *)(s + k)));
        if (k == bytes) continue;
        if (bytes > 16u) _mm_storeu_si128((__m128i *)(to + bytes - 16u), _mm_loadu_si128((const __m128i *)(s + bytes - 16u)));
        else memcpy(to, s, bytes);
    }
}

/* Only original guest indices enter this cache. Gather lists are temporary CPU permutations. */
static GvKeep *gv_index_slot(const XbpIndices *ix)
{
    u32 key = (u32)((uintptr_t)ix->data >> 1) ^ (ix->count * 40503u) ^ ix->prim;
    return &s_gv_indices[(key * 2654435761u) >> 22];
}

XbpIndices xbp_index_bounds(u32 prim, const u16 *data, u32 count)
{
    XbpIndices ix = {data, prim, count, 0, 0, GV_COPY};
    if (count >= 512u && s_gv_raw_index && xbp_gv_on()) {
        GvKeep *e = gv_index_slot(&ix);
        if (e->p == (const u8 *)data && e->bytes == count * 2u && e->prim == prim && e->lap == s_gv_lap &&
            !xbp_written(data, e->bytes, e->seen)) {
            ix.lo = e->lo, ix.hi = e->hi, ix.at = e->at;
            e->seen = xbp_written_gen();
            return ix;
        }
    }
    index_scan(&ix);
    return ix;
}

static void gv_index_put(const XbpIndices *ix, u32 at)
{
    if (!ix->data || ix->count < 512u || !xbp_watch_on()) return;
    *gv_index_slot(ix) = (GvKeep){.p = (const u8 *)ix->data, .bytes = ix->count * 2u, .at = at,
        .seen = xbp_written_gen(), .lap = s_gv_lap, .prim = ix->prim, .lo = ix->lo, .hi = ix->hi};
}

/* Upload b0, b2 and b3 in one Map. A shorter program can use a longer identical prefix. After
 * replacing it with a shorter prefix, growth must re-upload even when the old CPU tail matches. */
static int gv_constants(const DrawConstants *vals)
{
    const XbpGvDraw *g = g_xbp_gv;
    u32 rec = !g ? 0 : g->fixed ? GV_REC_SLOT : GV_REC_HEAD;
    u32 need = g ? g->vc_hi * 16u : 0;
    u32 slot = (need + 255u) & ~255u; /* D3D11.1 aligns the binding, not the bytes we have to compare or copy. */
    int vc = need && (need > s_gv_vc_bytes || memcmp(s_gv_vc_last, g_xbp_vc, need));
    int draw = !s_constants_valid || memcmp(vals, &s_constants, sizeof *vals);
    u32 bytes = rec + (vc ? slot : 0) + (draw ? GV_DRAW_SLOT : 0);
    if (!s_gv_cb_pos || s_gv_cb_pos + bytes > GV_CB) {
        s_gv_cb_pos = s_gv_vc_bytes = s_gv_vc_bound = 0;
        s_constants_valid = 0;
        draw = 1, vc = need != 0;
        bytes = rec + slot + GV_DRAW_SLOT;
    }
    s_draw_changed = draw;
    if (!bytes) return 1;
    u8 *p = (u8 *)map(s_gv_cb, &s_gv_cb_pos, bytes, GV_CB);
    if (!p) return 0;
    if (g) {
        s_gv_rec_at = s_gv_cb_pos, s_gv_rec_bytes = rec;
        memcpy(p + s_gv_rec_at, g->record, g->fixed ? sizeof *g->record : GV_REC_HEAD);
        s_gv_cb_pos += rec;
    }
    if (vc) {
        s_gv_vc_at = s_gv_cb_pos, s_gv_vc_bytes = need;
        memcpy(p + s_gv_vc_at, g_xbp_vc, need);
        memcpy(s_gv_vc_last, g_xbp_vc, need);
        s_gv_cb_pos += slot;
    }
    if (draw) {
        s_draw_at = s_gv_cb_pos;
        memcpy(p + s_draw_at, vals, sizeof *vals);
        s_constants = *vals, s_constants_valid = 1;
        s_gv_cb_pos += GV_DRAW_SLOT;
    }
    ID3D11DeviceContext_Unmap(g_gfx.ctx, (ID3D11Resource *)s_gv_cb, 0);
    return 1;
}

static void bind_constants(ID3D11DeviceContext *c, int geometry)
{
    if (s_gv_state > 0) {
        UINT first = s_draw_at / 16u, count = GV_DRAW_SLOT / 16u;
        if (geometry) ID3D11DeviceContext1_GSSetConstantBuffers1(s_ctx1, 0, 1, &s_gv_cb, &first, &count);
        else {
            ID3D11DeviceContext1_PSSetConstantBuffers1(s_ctx1, 0, 1, &s_gv_cb, &first, &count);
            ID3D11DeviceContext1_VSSetConstantBuffers1(s_ctx1, 0, 1, &s_gv_cb, &first, &count);
        }
    } else if (geometry) ID3D11DeviceContext_GSSetConstantBuffers(c, 0, 1, &s_cb);
    else {
        ID3D11DeviceContext_PSSetConstantBuffers(c, 0, 1, &s_cb);
        ID3D11DeviceContext_VSSetConstantBuffers(c, 0, 1, &s_cb);
    }
}

/* The draw's raw vertices (each stream's span once, or the gathered vertices), its indices less lo, record, constants
 * (xbp_d3d_gv_ring.h) */
static int gv_buffers(const XbpIndices *ix, u32 ni, const XbpTexInfo *ti, u32 slots, int keep_uv, int wide, int pre, u32 *ibase)
{
    const XbpGvDraw *g = g_xbp_gv;
    GvRecord *r = g->record;
    const u8 *gb[16];
    u32 gs[16], ge[16], gp[16], gn[16], ga[16], group[16], ng = 0, total = 0, n = g->gather ? g->gathered : g->span;
    u32 tables = g->fixed ? (u32)(sizeof r->tex + r->flags[3] * sizeof r->light[0]) : 0;
    u32 index_bytes = s_gv_raw_index ? (ni * 4u + 15u) & ~15u : 0;
    u32 index_at = ix->at, rest = ((tables + 15u) & ~15u) + (index_at == GV_COPY ? index_bytes : 0);
    u8 *p;
    for (u32 k = 0; k < 16u; k++) {
        u32 j = 0, end;
        if (!(r->in[k][3] & 0x10000u)) continue;
        while (j < ng && (gb[j] != g->base[k] || gs[j] != g->stride[k])) j++;
        if (j == ng) gb[j] = g->base[k], gs[j] = g->stride[k], ge[j] = 0, ng++;
        end = r->in[k][2] + xbp_vsh_type_bytes(r->in[k][3] & 255u);
        ge[j] = end > ge[j] ? end : ge[j];
        group[k] = j;
    }
    for (u32 j = 0; j < ng; j++) { /* gn: its bytes; ga: where its copy still is in the ring, or GV_COPY */
        gp[j] = g->gather ? (ge[j] + 3u) & ~3u : gs[j];
        gn[j] = g->gather ? gp[j] * n : (n - 1u) * gs[j] + ge[j];
        ga[j] = g->gather ? GV_COPY : gv_keep_find(gb[j], gn[j]);
        if (ga[j] == GV_COPY) total += (gn[j] + 15u) & ~15u;
    }
    if (!s_gv_raw_pos || s_gv_raw_pos + total + rest > GV_RAW) { /* this draw starts a lap: earlier copies are gone */
        s_gv_raw_pos = 0, total = 0;
        if (!++s_gv_lap) {
            memset(s_gv_indices, 0, sizeof s_gv_indices);
            memset(s_gv_keep, 0, sizeof s_gv_keep);
        }
        if (index_at != GV_COPY) rest += index_bytes, index_at = GV_COPY;
        for (u32 j = 0; j < ng; j++) ga[j] = GV_COPY, total += (gn[j] + 15u) & ~15u;
        if (total + rest > GV_RAW) return 0;
    }
    if (total + rest) {
        u32 at = 0;
        if ((p = (u8 *)map(s_gv_raw, &s_gv_raw_pos, total + rest, GV_RAW)) == NULL) return 0;
        p += s_gv_raw_pos;
        for (u32 j = 0; j < ng; j++) {
            if (ga[j] != GV_COPY) continue;
            ga[j] = s_gv_raw_pos + at;
            if (g->gather) gv_gather(p + at, gp[j], gb[j], gs[j], g->gather, n, ge[j]);
            else memcpy(p + at, gb[j], gn[j]), gv_keep_put(gb[j], gn[j], ga[j]);
            at += (gn[j] + 15u) & ~15u;
        }
        if (tables) {
            memcpy(p + at, r->tex, sizeof r->tex), memcpy(p + at + sizeof r->tex, r->light, r->flags[3] * sizeof r->light[0]);
            r->pad_head[0] = s_gv_raw_pos + at;
            at += (tables + 15u) & ~15u;
        }
        if (s_gv_raw_index && index_at == GV_COPY) {
            index_emit((u32 *)(p + at), ix, 0);
            index_at = s_gv_raw_pos + at;
            if (!g->gather) gv_index_put(ix, index_at);
        }
        ID3D11DeviceContext_Unmap(g_gfx.ctx, (ID3D11Resource *)s_gv_raw, 0);
        s_gv_raw_pos += total + rest;
    }
    for (u32 k = 0; k < 16u; k++)
        if (r->in[k][3] & 0x10000u) r->in[k][0] = ga[group[k]] + r->in[k][2], r->in[k][1] = gp[group[k]];
    r->pad_head[1] = wide != 0;
    if (wide) { /* xbp_d3d_scale.h widen_projection's terms, by its operations */
        float ratio = view_ratio(), sx = ratio > 1 ? 1 / ratio : 1, sy = ratio < 1 ? ratio : 1, cx = 0, cy = 0, kx, ky;
        if (pre && g_xd.vp[2] > 0 && g_xd.vp[3] > 0) {
            cx = (2 * g_xd.vp[0] + g_xd.vp[2]) / (float)s_w - 1;
            cy = 1 - (2 * g_xd.vp[1] + g_xd.vp[3]) / (float)s_h;
        }
        kx = cx * (1 - sx), ky = cy * (1 - sy);
        memcpy(&r->pad_head[2], &sx, 4), memcpy(&r->pad_head[3], &sy, 4), memcpy(&r->pad_head[4], &kx, 4), memcpy(&r->pad_head[5], &ky, 4);
    }
    for (u32 i = 0; i < 4u; i++) {
        int scale = i < slots && !keep_uv && ti[i].w;
        r->uvdiv[i][0] = scale ? (f32x)ti[i].w : 0, r->uvdiv[i][1] = scale ? (f32x)ti[i].h : 0;
    }
    if (s_gv_raw_index) *ibase = index_at / 4u;
    else {
        if ((p = (u8 *)map(s_ib, &s_ipos, ni, RING_I)) == NULL) return 0;
        *ibase = s_ipos;
        index_emit((u32 *)p + s_ipos, ix, 0);
        ID3D11DeviceContext_Unmap(g_gfx.ctx, (ID3D11Resource *)s_ib, 0);
        s_ipos += ni;
    }
    return 1;
}
