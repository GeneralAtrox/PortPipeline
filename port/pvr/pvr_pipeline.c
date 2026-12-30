/* Creates and binds the D3D11 batch pipeline, and uploads each scene.
 * Nearest existing: pvr_states.c - caches state objects but does not own shaders or scene buffers. */
#include <stdlib.h>
#include <string.h>
#include "pvr_pipeline.h"
#include "platform.h"
#include "play_hitch.h"
#include "pvr_vs.h"
#include "pvr_ps.h"

/* A dynamic buffer of at least `bytes`, recreated larger when needed (this pipeline's vertex and batch buffers). */
static int pvr_buffer_ensure(ID3D11Buffer **b, u32 *cap, u32 bytes, UINT bind, u32 stride)
{
    D3D11_BUFFER_DESC d;
    u32 n = *cap ? *cap : 1u << 20;
    if (*b && bytes <= *cap) return 1;
    while (n < bytes) n *= 2u;
    if (*b) ID3D11Buffer_Release(*b);
    *b = NULL;
    memset(&d, 0, sizeof d);
    d.ByteWidth = n;
    d.Usage = D3D11_USAGE_DYNAMIC;
    d.BindFlags = bind;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (stride) {
        d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        d.StructureByteStride = stride;
    }
    if (FAILED(ID3D11Device_CreateBuffer(g_gfx.dev, &d, NULL, b))) return 0;
    *cap = n;
    return 1;
}

static int pvr_buffer_upload(ID3D11Buffer *b, const void *data, u32 bytes)
{
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ID3D11DeviceContext_Map(g_gfx.ctx, (ID3D11Resource *)b, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return 0;
    memmove(m.pData, data, bytes);
    ID3D11DeviceContext_Unmap(g_gfx.ctx, (ID3D11Resource *)b, 0);
    return 1;
}


#define PUNCH_REF 1.0f /* PT_ALPHA_REF 0xff: only opaque texels pass */

typedef struct GpuBatch {
    u32 isp, tsp, tcw, flags;
    f32 uv_lim[4]; /* lowest u, v and highest u, v sampled (pvr_uv_clamp.c) */
} GpuBatch;

typedef struct FrameConsts {
    f32 depth_scale, fog_density, punch_ref, shadow_alpha; /* shadow_alpha: 1 - the cheap shadow intensity */
    f32 fog_color[4], fog_vertex[4], clamp_min[4], clamp_max[4];
    u32 fog_table[128];
    f32 wide[4]; /* x: 1 / port_widescreen(), y: 1 / port_tallscreen() */
} FrameConsts;

static ID3D11VertexShader *g_vs;
static ID3D11PixelShader *g_ps;
static ID3D11InputLayout *g_layout;
static ID3D11Buffer *g_vb, *g_bb;
ID3D11Buffer *g_pvr_frame_cb;
static ID3D11ShaderResourceView *g_bb_srv;
static u32 g_vb_cap, g_bb_cap;
static ID3D11Texture2D *g_depth;
ID3D11DepthStencilView *g_pvr_dsv;
static u32 g_depth_w, g_depth_h;
ID3D11ShaderResourceView **g_pvr_batch_srvs;
static ID3D11ShaderResourceView **g_allocated_srv;
static GpuBatch *g_gpu;
static u32 g_srv_cap, g_gpu_cap;
static const PvrUvRun *g_runs; /* the scene's records of g_gpu */
static u32 g_nrun;
static const char *const k_timers[PVR_T_END - PVR_T_TEX] = {"pvr textures", "pvr batch and constant upload", "pvr vertex upload",
    "pvr clears", "pvr pipeline bind", "pvr batch states", "pvr draw calls", "pvr modifier volumes and autosort",
    "pvr wait for the graphics lock", "pvr ta log once"}; /* the PVR_T_* timers (pvr_int.h) */

static int make_pipeline(void)
{
    static const D3D11_INPUT_ELEMENT_DESC el[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_B8G8R8A8_UNORM, 0, 20, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 1, DXGI_FORMAT_B8G8R8A8_UNORM, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"BATCH", 0, DXGI_FORMAT_R32_UINT, 0, 28, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    D3D11_BUFFER_DESC d;
    perf_kit_timers(k_timers, PVR_T_END - PVR_T_TEX);
    if (FAILED(ID3D11Device_CreateVertexShader(g_gfx.dev, g_pvr_vs, sizeof g_pvr_vs, NULL, &g_vs)) ||
        FAILED(ID3D11Device_CreatePixelShader(g_gfx.dev, g_pvr_ps, sizeof g_pvr_ps, NULL, &g_ps)) ||
        FAILED(ID3D11Device_CreateInputLayout(g_gfx.dev, el, 5, g_pvr_vs, sizeof g_pvr_vs, &g_layout)))
        return 0;
    memset(&d, 0, sizeof d);
    d.ByteWidth = sizeof(FrameConsts);
    d.Usage = D3D11_USAGE_DYNAMIC;
    d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    return SUCCEEDED(ID3D11Device_CreateBuffer(g_gfx.dev, &d, NULL, &g_pvr_frame_cb));
}

static int init_pipeline(void)
{
    if (g_vs) return 1;
    u64 hitch = hitch_begin();
    int ok = make_pipeline();
    hitch_end(HT_SHADER, hitch);
    return ok;
}

static int ensure_depth(void)
{
    D3D11_TEXTURE2D_DESC d;
    if (g_pvr_rtt) return g_pvr_dsv != NULL; /* private depth surface, display depth stays live */
    if (g_pvr_dsv && g_depth_w == g_gfx.draw_w && g_depth_h == g_gfx.draw_h) return 1;
    if (g_pvr_dsv) ID3D11DepthStencilView_Release(g_pvr_dsv);
    if (g_depth) ID3D11Texture2D_Release(g_depth);
    g_pvr_dsv = NULL;
    g_depth = NULL;
    memset(&d, 0, sizeof d);
    d.Width = g_gfx.draw_w;
    d.Height = g_gfx.draw_h;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT; /* the stencil is for modifier volumes */
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &g_depth)) ||
        FAILED(ID3D11Device_CreateDepthStencilView(g_gfx.dev, (ID3D11Resource *)g_depth, NULL, &g_pvr_dsv)))
        return 0;
    g_depth_w = g_gfx.draw_w;
    g_depth_h = g_gfx.draw_h;
    return 1;
}

/* Textures for every batch (decoded on first use), and the batch states the pixel shader reads: a record for each run of
 * triangles with the same limits. */
static int prepare_batches(PvrScene *s)
{
    u32 n = s->nbatch ? s->nbatch : 1u;
    u64 t = perf_timer_begin();
    int ok;
    if (n > g_srv_cap) {
        void *a = realloc(g_allocated_srv, n * sizeof *g_pvr_batch_srvs);
        if (!a) return 0;
        g_allocated_srv = a;
        g_srv_cap = n;
    }
    g_pvr_batch_srvs = g_allocated_srv;
    for (u32 i = 0; i < s->nbatch; i++) {
        const PvrBatch *bt = &s->batch[i];
        g_pvr_batch_srvs[i] = bt->flags & PVR_BF_TEXTURE ? pvr_tex_get(bt->tcw, bt->tsp) : NULL;
    }
    if (!g_pvr_rtt) pvr_wide_scene(s);
    g_runs = pvr_uv_runs(s, g_pvr_batch_srvs, &g_nrun);
    n = g_nrun ? g_nrun : 1u;
    if (n > g_gpu_cap) {
        void *a = realloc(g_gpu, n * sizeof *g_gpu);
        if (!a) return 0;
        g_gpu = a;
        g_gpu_cap = n;
    }
    memset(g_gpu, 0, sizeof *g_gpu);
    for (u32 i = 0; i < g_nrun; i++) {
        const PvrBatch *bt = &s->batch[g_runs[i].batch];
        g_gpu[i].isp = bt->isp;
        g_gpu[i].tsp = bt->tsp;
        g_gpu[i].tcw = bt->tcw;
        g_gpu[i].flags = g_pvr_batch_srvs[g_runs[i].batch] ? bt->flags : bt->flags & ~PVR_BF_TEXTURE;
        memcpy(g_gpu[i].uv_lim, g_runs[i].lim, sizeof g_gpu[i].uv_lim);
    }
    perf_timer_end(PVR_T_TEX, t);
    t = perf_timer_begin();
    if (g_bb_srv && n * sizeof(GpuBatch) > g_bb_cap) {
        ID3D11ShaderResourceView_Release(g_bb_srv);
        g_bb_srv = NULL;
    }
    if (!pvr_buffer_ensure(&g_bb, &g_bb_cap, n * (u32)sizeof(GpuBatch), D3D11_BIND_SHADER_RESOURCE, sizeof(GpuBatch)))
        return 0;
    if (!g_bb_srv) {
        D3D11_SHADER_RESOURCE_VIEW_DESC v;
        memset(&v, 0, sizeof v);
        v.Format = DXGI_FORMAT_UNKNOWN;
        v.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        v.Buffer.NumElements = g_bb_cap / (u32)sizeof(GpuBatch);
        if (FAILED(ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)g_bb, &v, &g_bb_srv))) return 0;
    }
    ok = pvr_buffer_upload(g_bb, g_gpu, n * (u32)sizeof(GpuBatch));
    perf_timer_end(PVR_T_UPLOAD, t);
    return ok;
}

static f32 frame_consts(const PvrScene *s)
{
    FrameConsts c;
    u64 t;
    memset(&c, 0, sizeof c);
    c.depth_scale = pvr_depth_scale(s->max_z, g_pvr.bg_xyz[0][2]);
    c.fog_density = pvr_fog_density(g_pvr.fog_density);
    c.punch_ref = PUNCH_REF - (1.0f / 1048576.0f);
    c.shadow_alpha = g_pvr.shadow < 0 ? 0.0f : 1.0f - (f32)g_pvr.shadow / 256.0f;
    pvr_argb_float(g_pvr.fog_color, c.fog_color);
    pvr_argb_float(g_pvr.fog_vertex, c.fog_vertex);
    pvr_argb_float(g_pvr.clamp_min, c.clamp_min);
    pvr_argb_float(g_pvr.clamp_max, c.clamp_max);
    for (u32 i = 0; i < 128u; i++) c.fog_table[i] = g_pvr_debug & PVR_DBG_NOFOG ? 0u : g_pvr.fog_table[i];
    c.wide[0] = 1.0f / port_widescreen();
    c.wide[1] = 1.0f / port_tallscreen();
    t = perf_timer_begin();
    pvr_buffer_upload(g_pvr_frame_cb, &c, sizeof c);
    perf_timer_end(PVR_T_UPLOAD, t);
    return c.depth_scale;
}

/* The frame target, depth buffer and batch pipeline (again after an autosort resolve). */
void pvr_bind_pipeline(void)
{
    ID3D11DeviceContext *cx = g_gfx.ctx;
    D3D11_VIEWPORT vp = {0.0f, 0.0f, (f32)g_gfx.draw_w, (f32)g_gfx.draw_h, 0.0f, 1.0f};
    UINT stride = sizeof(PvrVtx), offset = 0;
    u64 t = perf_timer_begin();
    ID3D11DeviceContext_OMSetRenderTargets(cx, 1, &g_gfx.draw_rtv, g_pvr_dsv);
    ID3D11DeviceContext_RSSetViewports(cx, 1, &vp);
    ID3D11DeviceContext_RSSetState(cx, pvr_raster_state());
    ID3D11DeviceContext_IASetInputLayout(cx, g_layout);
    ID3D11DeviceContext_IASetPrimitiveTopology(cx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_IASetVertexBuffers(cx, 0, 1, &g_vb, &stride, &offset);
    ID3D11DeviceContext_VSSetShader(cx, g_vs, NULL, 0);
    ID3D11DeviceContext_VSSetConstantBuffers(cx, 0, 1, &g_pvr_frame_cb);
    ID3D11DeviceContext_PSSetShader(cx, g_ps, NULL, 0);
    ID3D11DeviceContext_PSSetConstantBuffers(cx, 0, 1, &g_pvr_frame_cb);
    ID3D11DeviceContext_PSSetShaderResources(cx, 1, 1, &g_bb_srv);
    perf_timer_end(PVR_T_BIND, t);
}

/* The scene's vertices, each with the number of its record. The scene keeps its own numbers (pvr_scanout.c compares
 * them), so a batch in several records is renumbered on the way out. */
static int upload_vertices(const PvrScene *s)
{
    D3D11_MAPPED_SUBRESOURCE m;
    PvrVtx *out;
    if (g_nrun == s->nbatch) return pvr_buffer_upload(g_vb, s->vtx, s->nvtx * (u32)sizeof(PvrVtx));
    if (FAILED(ID3D11DeviceContext_Map(g_gfx.ctx, (ID3D11Resource *)g_vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return 0;
    out = m.pData;
    for (u32 r = 0; r < g_nrun; r++)
        for (u32 i = g_runs[r].first, end = i + g_runs[r].count; i < end; i++) {
            PvrVtx v = s->vtx[i];
            v.batch = r;
            out[i] = v;
        }
    ID3D11DeviceContext_Unmap(g_gfx.ctx, (ID3D11Resource *)g_vb, 0);
    return 1;
}

int pvr_upload_scene(PvrScene *s, f32 *scale)
{
    u64 t;
    if (!init_pipeline() || !ensure_depth() || !prepare_batches(s)) return 0;
    t = perf_timer_begin();
    if (s->nvtx && (!pvr_buffer_ensure(&g_vb, &g_vb_cap, s->nvtx * (u32)sizeof(PvrVtx),
        D3D11_BIND_VERTEX_BUFFER, 0) || !upload_vertices(s)))
        return 0;
    perf_timer_end(PVR_T_VERTS, t);
    *scale = frame_consts(s);
    return 1;
}
