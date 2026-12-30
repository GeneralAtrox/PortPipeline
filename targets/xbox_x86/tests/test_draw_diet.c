/* Isolated x64 fixture. Use a real WARP context and Windows write watch, no window or guest image. */
#include <assert.h>
#include <windows.h>
static unsigned queries;
static UINT watched(DWORD flags, void *p, SIZE_T bytes, void **pages, ULONG_PTR *n, DWORD *gran)
{
    queries++;
    return GetWriteWatch(flags, p, bytes, pages, n, gran);
}
#define GetWriteWatch watched
#include "xbp_d3d_tex.c"
#undef XBP_WRITTEN_STATE
#include "xbp_d3d.h"
#include "xbp_display.h"
#include "present.h"
#include "xbp_late.h"
#include <d3d11_1.h>
#include <math.h>
#include "xbp_d3d_gv.h"
#include "xbp_d3d_index.h"
#define NCACHE 64u
#define RING_I 196608u
static u32 s_no_overwrite, s_samples, s_ipos, s_w, s_h;
static int s_gv_state;
static ID3D11DeviceContext1 *s_ctx1;
static ID3D11Buffer *s_cb, *s_ib;
static ID3D11RasterizerState *s_rs[NCACHE];
static float view_ratio(void) { return 1; }
static void blend_factor(float f[4]) { memset(f, 0, 16); }
static ID3D11BlendState *blend_state(void) { return NULL; }
static ID3D11DepthStencilState *depth_state(void) { return NULL; }
#include "xbp_d3d_draw_state.h"
#include "xbp_d3d_dirty.h"
#include "xbp_d3d_gv_ring.h"
#define F(w, bit, n) ((ins[w] >> (bit)) & ((1u << (n)) - 1u))
#include "xbp_d3d_vsh_plan.h"

GfxState g_gfx;
XbpD3d g_xd;
XbpDisplay xbp_display;
XbpGvDraw *g_xbp_gv;
int xbp_gv_default(void) { return 1; }
int xbp_gv_on(void) { return 1; }
f32x g_xbp_vc[192][4];
int xbp_late_on, g_work_on = 1;
u64 xbp_late_acc[XL_N], g_work_now[WC_N];
u8 *xbp_mem;
#ifndef HITCH_NONE
__declspec(thread) u64 hitch_ticks[HT_COUNT];
__declspec(thread) u32 hitch_calls[HT_COUNT];
#endif
XbpTexFn xbp_tex_hook;
int pad_art_style(void) { return 0; }
#ifndef HITCH_NONE
u64 hitch_begin(void) { return 0; }
#endif
u32 rd32(u32 a) { return *(u32 *)(xbp_mem + (a & XBP_RAM_MASK)); }
u8 *xbp_ram(u32 a, u32 n) { assert(n <= XBP_RAM_SIZE - (a & XBP_RAM_MASK)); return xbp_mem + (a & XBP_RAM_MASK); }
u32 xbp_level_offset(const XbpTexInfo *t, u32 l) { (void)t; assert(!l); return 0; }
u32 xbp_cube_stride(const XbpTexInfo *t) { assert(!t->cube); return 0; }
int xbp_tex_head(u32 res, XbpTexHead *h) { (void)res; *h = (XbpTexHead){0}; return 0; }
void port_log(const char *fmt, ...) { (void)fmt; }
char *const *host_args(int *n)
{
    static char *args[] = {"test", "--xbox-write-watch", "on"};
    *n = 3;
    return args;
}
int port_option(const char *id) { (void)id; return 0; }
int host_fixed_clock(void) { return 1; }
int input_scripted(void) { return 0; }
u32 xbp_vsh_type_bytes(u32 type) { (void)type; return 16; }

/* Independent list expansion: append each completed segment or triangle in input order. */
static u32 reference(u32 prim, u32 n, u32 *order)
{
    u32 k = 0;
    for (u32 i = 0; i < n; ++i) {
        if (prim == 1) order[k++] = i;
        if ((prim == 2 && i % 2) || ((prim == 3 || prim == 4) && i)) {
            order[k++] = i - 1; order[k++] = i;
        }
        if ((prim == 5 && i % 3 == 2) || (prim == 6 && i >= 2)) {
            order[k++] = i - 2 + (prim == 6 && i % 2);
            order[k++] = i - 1 - (prim == 6 && i % 2);
            order[k++] = i;
        }
        if ((prim == 7 || prim == 10) && i >= 2) {
            order[k++] = 0; order[k++] = i - 1; order[k++] = i;
        }
        if (i >= 3 && ((prim == 8 && i % 4 == 3) || (prim == 9 && i % 2))) {
            order[k++] = i - 3; order[k++] = i - 2; order[k++] = i - 1;
            order[k++] = i - (prim == 8 ? 3 : 2);
            order[k++] = i - (prim == 8);
            order[k++] = i - (prim == 9);
        }
    }
    if (prim == 3 && n > 2) { order[k++] = n - 1; order[k++] = 0; }
    return k;
}

static void indices(void)
{
    u16 storage[80];
    u32 order[200], out[200];
    for (u32 value = 0; value <= 65535; value += 21845) {
        for (u32 j = 0; j < 80; ++j) storage[j] = (u16)value;
        XbpIndices ix = xbp_index_bounds(5, storage, 80);
        assert(ix.lo == value && ix.hi == value + 1);
    }
    for (u32 offset = 0; offset < 8; ++offset) for (u32 n = 0; n <= 65; ++n) {
        u16 *src = storage + offset;
        u32 lo = n ? 65535u : 0, hi = 0;
        for (u32 i = 0; i < n; ++i) {
            src[i] = (u16)(i == n / 2 ? 65535u : (i * 5261u + 713u) & 65535u);
            if (src[i] < lo) lo = src[i];
            if (src[i] >= hi) hi = src[i] + 1u;
        }
        for (u32 prim = 0; prim <= 11; ++prim) {
            XbpIndices ix = xbp_index_bounds(prim, src, n);
            assert(ix.lo == lo && ix.hi == hi);
            u32 k = reference(prim, n, order);
            assert(index_count(prim, n) == k);
            for (int indexed = 1; indexed >= 0; --indexed) {
                if (!indexed) ix.data = NULL, ix.lo = 0;
                out[k] = ~0u;
                index_emit(out, &ix, 41);
                assert(out[k] == ~0u);
                for (u32 j = 0; j < k; ++j)
                    assert(out[j] == (indexed ? src[order[j]] - lo : order[j]) + 41u);
            }
        }
    }
}

static void constants(void)
{
    XbpVsh vs = {0};
    vs.n = 1;
    vs.code[0][1] = (1u << 21) | (16u << 13); /* MOV oPos, c16 */
    vs.code[0][2] = 3u << 26;
    vs.code[0][3] = 0xf001u;
    assert(vp_plan(&vs)->vc_hi == 17);
    vs.code[0][3] |= 2;
    assert(vp_plan(&vs)->vc_hi == 192);
    vs.code[0][3] = 1;
    assert(!vp_plan(&vs)->vc_hi);

    GvRecord record = {0};
    XbpGvDraw draw = {.record = &record, .vc_hi = 17};
    DrawConstants vals = {0};
    g_xbp_gv = &draw;
    vals.points[3] = 123;
    g_xbp_vc[16][3] = 77;
    assert(gv_constants(&vals) && s_gv_vc_bytes == 17 * 16 && s_draw_changed);
    u32 old = s_gv_vc_at;
    g_xbp_vc[17][0] = 11;
    assert(gv_constants(&vals) && old == s_gv_vc_at && !s_draw_changed);
    draw.vc_hi = 1;
    g_xbp_vc[0][0] = 5;
    assert(gv_constants(&vals) && s_gv_vc_bytes == 16);
    draw.vc_hi = 17;
    assert(gv_constants(&vals) && s_gv_vc_bytes == 17 * 16);
    s_gv_cb_pos = GV_CB - 256;
    s_gv_vc_bound = 999;
    assert(gv_constants(&vals) && s_draw_changed && !s_gv_vc_bound);
    assert(!s_gv_rec_at && s_gv_cb_pos == GV_REC_HEAD + 512 + GV_DRAW_SLOT);
    bind_constants(g_gfx.ctx, 0);
    bind_constants(g_gfx.ctx, 1);
    UINT first = 0, count = 0;
    ID3D11Buffer *bound = NULL;
    ID3D11DeviceContext1_PSGetConstantBuffers1(s_ctx1, 0, 1, &bound, &first, &count);
    assert(bound == s_gv_cb && first * 16 == s_draw_at && count * 16 == GV_DRAW_SLOT);
    ID3D11Buffer_Release(bound);
    D3D11_BUFFER_DESC d = {.ByteWidth = GV_CB, .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ};
    ID3D11Buffer *copy;
    assert(SUCCEEDED(ID3D11Device_CreateBuffer(g_gfx.dev, &d, NULL, &copy)));
    ID3D11DeviceContext_CopyResource(g_gfx.ctx, (ID3D11Resource *)copy, (ID3D11Resource *)s_gv_cb);
    D3D11_MAPPED_SUBRESOURCE m;
    assert(SUCCEEDED(ID3D11DeviceContext_Map(g_gfx.ctx, (ID3D11Resource *)copy, 0, D3D11_MAP_READ, 0, &m)));
    assert(!memcmp((u8 *)m.pData + s_gv_vc_at, g_xbp_vc, 17 * 16));
    assert(!memcmp((u8 *)m.pData + s_draw_at, &vals, sizeof vals));
    ID3D11DeviceContext_Unmap(g_gfx.ctx, (ID3D11Resource *)copy, 0);
    ID3D11Buffer_Release(copy);
    g_xbp_gv = NULL;
}

static void dirty(void)
{
    D3D11_VIEWPORT vp = {0, 0, 640, 480, 0, 1};
    ID3D11DeviceContext *c = g_gfx.ctx;
    bind_draw_state(c, XG_TRIS, &vp, NULL);
    s_draw_pipeline_bound = 1;
    D3D11_PRIMITIVE_TOPOLOGY topo;
    ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    bind_draw_state(c, XG_TRIS, &vp, NULL);
    ID3D11DeviceContext_IAGetPrimitiveTopology(c, &topo);
    assert(topo == D3D11_PRIMITIVE_TOPOLOGY_POINTLIST); /* redundant bind skipped */
    xbp_d3d_dirty_reset();
    assert(!s_draw_pipeline_bound && !s_dirty.raster && !s_dirty.blend && !s_dirty.depth);
    bind_draw_state(c, XG_TRIS, &vp, NULL);
    ID3D11DeviceContext_IAGetPrimitiveTopology(c, &topo);
    assert(topo == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    s_draw_pipeline_bound = 1;
    g_xd.simple[0x1a] = 37;
    g_xd.scissor_count = 1;
    vp.Width = 320;
    bind_draw_state(c, XG_TRIS, &vp, NULL);
    assert(s_dirty.ref == 37 && s_dirty.vp.Width == 320 && (s_dirty.key.flags & 8));
}

static void spans(void)
{
    xbp_mem = VirtualAlloc(NULL, WW_BYTES, MEM_COMMIT | MEM_RESERVE | MEM_WRITE_WATCH, PAGE_READWRITE);
    assert(xbp_mem && xbp_watch_on());
    u16 *src = (u16 *)(xbp_mem + 4094);
    for (u32 i = 0; i < 512; ++i) src[i] = (u16)(42 + i);
    xbp_written_frame();
    GvRecord record = {0};
    XbpGvDraw draw = {.record = &record, .span = 512};
    g_xbp_gv = &draw;
    XbpIndices ix = xbp_index_bounds(5, src, 512);
    u32 at, old;
    assert(ix.at == GV_COPY && ix.lo == 42 && ix.hi == 554 && s_gv_raw_index);
    assert(gv_buffers(&ix, 510, NULL, 0, 0, 0, 0, &at));
    ix = xbp_index_bounds(5, src, 512);
    assert(ix.at == at * 4 && ix.lo == 42 && ix.hi == 554);
    assert(xbp_index_bounds(6, src, 512).at == GV_COPY);
    assert(xbp_index_bounds(5, src, 511).at == GV_COPY);
    u64 maps = g_work_now[WC_UPLOADS];
    assert(gv_buffers(&ix, 510, NULL, 0, 0, 0, 0, &old) && old == at && maps == g_work_now[WC_UPLOADS]);
    src[511] = 65535;
    ix = xbp_index_bounds(5, src, 512);
    assert(ix.at == GV_COPY && ix.hi == 65536);
    xbp_written_frame();
    assert(gv_buffers(&ix, 510, NULL, 0, 0, 0, 0, &at));
    ix = xbp_index_bounds(5, src, 512);
    assert(ix.at != GV_COPY);
    s_gv_raw_pos = GV_RAW;
    draw.fixed = 1; /* extra table forces wrap even on an index hit */
    old = s_gv_lap;
    assert(gv_buffers(&ix, 510, NULL, 0, 0, 0, 0, &at) && s_gv_lap != old);
    assert(at * 4 == sizeof record.tex);
    u8 *vb = xbp_mem + 16384;
    gv_keep_put(vb, 16384, 123);
    assert(gv_keep_find(vb, 16384) == 123);
    unsigned calls = queries;
    assert(gv_keep_find(vb, 16384) == 123 && queries == calls + !s_coalesce);
    vb[16383] = 42;
    assert(gv_keep_find(vb, 16384) == GV_COPY);
    XbpTexHead h = {.ok = 1, .res = 1, .t = {.data = 65536, .fmt = 0x12, .w = 64, .h = 64,
                                               .bpp = 32, .pitch = 256, .levels = 1}};
    void *first = xbp_tex_view(&h, 0);
    assert(first && xbp_tex_view(&h, 0) == first);
    calls = queries;
    assert(xbp_tex_view(&h, 0) == first && queries == calls + !s_coalesce);
    xbp_mem[65536 + 16383] = 1;
    void *changed = xbp_tex_view(&h, 0);
    assert(changed && changed != first);
    rw_texture_clear();
    assert(!s_snapshot_bytes);
    assert(!s_constants_valid && !s_gv_cb_pos && !s_draw_pipeline_bound);
    assert(xbp_index_bounds(5, src, 512).at == GV_COPY);
    assert(gv_keep_find(vb, 16384) == GV_COPY);
    VirtualFree(xbp_mem, 0, MEM_RELEASE);
    g_xbp_gv = NULL;
}

int main(void)
{
    indices();
    assert(SUCCEEDED(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, 0, NULL, 0, D3D11_SDK_VERSION,
                                       &g_gfx.dev, NULL, &g_gfx.ctx)));
    assert(SUCCEEDED(ID3D11DeviceContext_QueryInterface(g_gfx.ctx, &IID_ID3D11DeviceContext1, (void **)&s_ctx1)));
    s_no_overwrite = s_gv_state = 1;
    assert(gv_rings_make());
    constants();
    dirty();
    spans();
    return 0;
}
