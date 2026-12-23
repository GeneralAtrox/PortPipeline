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
#define GV_VC_SLOT 3072u
#define GV_COPY ~0u
#define GV_KEEP_MIN 16384u
#define GV_KEEPS 1024u

typedef struct GvKeep {
    const u8 *p;
    u32 bytes, at, seen, lap; /* at: its byte offset in the raw ring; seen: xbp_written_gen() when it was the same */
} GvKeep;
static GvKeep s_gv_keep[GV_KEEPS];
static ID3D11Buffer *s_gv_raw, *s_gv_cb, *s_ib_bound;
static ID3D11ShaderResourceView *s_gv_srv[2]; /* t8 ring, t9 table */
static u32 s_gv_raw_pos, s_gv_lap; /* lap: raised with every DISCARD of the raw ring */
static u32 s_gv_cb_pos, s_gv_rec_at, s_gv_rec_bytes, s_gv_vc_at, s_gv_vc_bound; /* vc_bound: 0 none, else vc_at + 1 */
static int s_gv_raw_index, s_gv_vc_valid; /* raw_index: the raw ring is an index buffer too */
static f32x s_gv_vc_last[192][4];
static u64 s_gv_kept, s_gv_kept_bytes, s_gv_copied_bytes;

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
    s_gv_raw_pos = 0, s_gv_cb_pos = 0, s_gv_vc_valid = 0;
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
        xbp_written(p, bytes, e->seen)) return GV_COPY;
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

static void gv_indices(u32 *to, const u32 *idx, u32 n, u32 lo)
{
    const __m128i less = _mm_set1_epi32((int)lo);
    u32 k = 0;
    for (; k + 4u <= n; k += 4u)
        _mm_storeu_si128((__m128i *)(to + k), _mm_sub_epi32(_mm_loadu_si128((const __m128i *)(idx + k)), less));
    for (; k < n; k++) to[k] = idx[k] - lo;
}

/* The record, and a program's constants when they are not the last ones in the ring, by one Map */
static int gv_constants(const GvRecord *r, int fixed)
{
    u32 rec = fixed ? GV_REC_SLOT : GV_REC_HEAD;
    int vc = !fixed && (!s_gv_vc_valid || memcmp(s_gv_vc_last, g_xbp_vc, sizeof s_gv_vc_last));
    u8 *p;
    if (!s_gv_cb_pos || s_gv_cb_pos + rec + (vc ? GV_VC_SLOT : 0) > GV_CB) /* DISCARD: the last constants go with it */
        s_gv_cb_pos = 0, s_gv_vc_valid = 0, s_gv_vc_bound = 0, vc = !fixed;
    if ((p = (u8 *)map(s_gv_cb, &s_gv_cb_pos, rec + (vc ? GV_VC_SLOT : 0), GV_CB)) == NULL) return 0;
    memcpy(p + s_gv_cb_pos, r, fixed ? sizeof *r : GV_REC_HEAD);
    if (vc) memcpy(p + s_gv_cb_pos + rec, g_xbp_vc, sizeof s_gv_vc_last);
    ID3D11DeviceContext_Unmap(g_gfx.ctx, (ID3D11Resource *)s_gv_cb, 0);
    s_gv_rec_at = s_gv_cb_pos, s_gv_rec_bytes = rec;
    s_gv_cb_pos += rec;
    if (!vc) return 1;
    s_gv_vc_at = s_gv_cb_pos, s_gv_cb_pos += GV_VC_SLOT;
    memcpy(s_gv_vc_last, g_xbp_vc, sizeof s_gv_vc_last), s_gv_vc_valid = 1;
    return 1;
}
