/* The Scrubber's draw-id pixel picking: its lifecycle and the companion draw (scrub_pick.h). The console calls
 * scrub_pick_begin_frame at the start of a frame it renders, scrub_pick_add_draw and scrub_pick_begin_draw/end_draw
 * around each real draw, and scrub_pick_end_frame once the frame is done. Armed by g_scrub_arm_next, one frame at a time. */
#include <stdlib.h>
#include <string.h>
#include "scrub_pick_int.h"
#include "scrub_pick_hlsl.h"

ScrubPick g_sp;
volatile int g_scrub_arm_next; /* the window thread can arm during guest submission */
int g_scrub_pick_active, g_scrub_replaying, g_scrub_near_high;

#define SP_RELEASE(p) ((void)((p) ? (((IUnknown *)(p))->lpVtbl->Release((IUnknown *)(p)), (p) = NULL, 0) : 0))

const char *scrub_pick_prelude(void) { return scrub_pick_hlsl_prelude; }

const char *scrub_pass_name(int t)
{
    static const char *const name[] = {"opaque", "alpha", "hud", "shadow", "post"};
    return t >= 0 && t < 5 ? name[t] : "unknown";
}

/* Depth-stencil states with the writes off, one per state the console draws with (the pick pass must leave the depth
 * buffer as the real draw expects it). */
typedef struct DssClone { D3D11_DEPTH_STENCIL_DESC desc; ID3D11DepthStencilState *state; } DssClone;
static DssClone g_dss[32];
static u32 g_dss_n;

static ID3D11DepthStencilState *read_only(ID3D11DepthStencilState *cur)
{
    D3D11_DEPTH_STENCIL_DESC d;
    if (cur) ID3D11DepthStencilState_GetDesc(cur, &d);
    else {
        memset(&d, 0, sizeof d);
        d.DepthEnable = TRUE, d.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL, d.DepthFunc = D3D11_COMPARISON_LESS;
    }
    d.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    d.StencilWriteMask = 0;
    for (u32 i = 0; i < g_dss_n; i++)
        if (!memcmp(&g_dss[i].desc, &d, sizeof d)) return g_dss[i].state;
    if (g_dss_n == _countof(g_dss)) {
        /* More stencil combinations than cached slots. Reuse the oldest clone. */
        SP_RELEASE(g_dss[0].state);
        g_dss_n--;
        memmove(g_dss, g_dss + 1, g_dss_n * sizeof *g_dss);
    }
    if (FAILED(ID3D11Device_CreateDepthStencilState(g_gfx.dev, &d, &g_dss[g_dss_n].state))) return NULL;
    g_dss[g_dss_n].desc = d;
    return g_dss[g_dss_n++].state;
}

static ID3DBlob *compile(const char *src, const char *entry, const char *target)
{
    typedef HRESULT (WINAPI *Compile)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO *, ID3DInclude *, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob **, ID3DBlob **);
    HMODULE dll = LoadLibraryW(L"d3dcompiler_47.dll");
    Compile fn = dll ? (Compile)(void *)GetProcAddress(dll, "D3DCompile") : NULL;
    ID3DBlob *code = NULL, *err = NULL;
    if (fn && FAILED(fn(src, strlen(src), "scrub_pick", NULL, NULL, entry, target, 0, 0, &code, &err)))
        port_log("scrub: %s failed: %s\n", entry, err ? (const char *)ID3D10Blob_GetBufferPointer(err) : "");
    if (err) ID3D10Blob_Release(err);
    return code;
}

static int make_buffer(u32 bytes, D3D11_USAGE usage, UINT bind, UINT cpu, UINT misc, const void *init, ID3D11Buffer **out)
{
    D3D11_BUFFER_DESC d = {bytes, usage, bind, cpu, misc, 0};
    D3D11_SUBRESOURCE_DATA s = {init, 0, 0};
    return SUCCEEDED(ID3D11Device_CreateBuffer(g_gfx.dev, &d, init ? &s : NULL, out));
}

static int make_targets(void)
{
    static const UINT zero[4] = {0};
    for (u32 k = 0; k < SP_TARGETS; k++) {
        const UINT slices = k == SP_STACK ? SCRUB_STACK : k == SP_DEPTH ? SP_DEPTHS : 1;
        const DXGI_FORMAT fmt = k == SP_DEPTH ? DXGI_FORMAT_R32_FLOAT : DXGI_FORMAT_R32_UINT;
        D3D11_TEXTURE2D_DESC d = {0};
        D3D11_UNORDERED_ACCESS_VIEW_DESC u = {fmt, slices > 1 ? D3D11_UAV_DIMENSION_TEXTURE2DARRAY : D3D11_UAV_DIMENSION_TEXTURE2D};
        D3D11_SHADER_RESOURCE_VIEW_DESC s = {fmt, slices > 1 ? D3D11_SRV_DIMENSION_TEXTURE2DARRAY : D3D11_SRV_DIMENSION_TEXTURE2D};
        d.Width = g_sp.cw, d.Height = g_sp.ch, d.MipLevels = 1, d.ArraySize = slices;
        d.Format = fmt, d.SampleDesc.Count = 1, d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        if (slices > 1) u.Texture2DArray.ArraySize = slices, s.Texture2DArray.MipLevels = 1, s.Texture2DArray.ArraySize = slices;
        else s.Texture2D.MipLevels = 1;
        if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &g_sp.tex[k])) ||
            FAILED(ID3D11Device_CreateUnorderedAccessView(g_gfx.dev, (ID3D11Resource *)g_sp.tex[k], &u, &g_sp.uav[k])) ||
            FAILED(ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)g_sp.tex[k], &s, &g_sp.srv[k]))) return 0;
        ID3D11DeviceContext_ClearUnorderedAccessViewUint(g_gfx.ctx, g_sp.uav[k], zero);
    }
    return 1;
}

static int make_stats(void)
{
    D3D11_UNORDERED_ACCESS_VIEW_DESC u = {DXGI_FORMAT_R32_TYPELESS, D3D11_UAV_DIMENSION_BUFFER};
    u32 *init = malloc(SCRUB_MAX_DRAWS * 20u);
    ID3DBlob *code = compile(scrub_pick_hlsl_stats, "cs_pick_stats", "cs_5_0");
    int ok = init && code;
    if (ok) {
        for (u32 i = 0; i < SCRUB_MAX_DRAWS; i++) init[i*5] = 0, init[i*5+1] = init[i*5+2] = 0xffffffffu, init[i*5+3] = init[i*5+4] = 0;
        u.Buffer.NumElements = SCRUB_MAX_DRAWS * 5u, u.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        ok = make_buffer(SCRUB_MAX_DRAWS * 20u, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, init, &g_sp.stats_init) &&
             make_buffer(SCRUB_MAX_DRAWS * 20u, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, init, &g_sp.stats) &&
             make_buffer(SCRUB_MAX_DRAWS * 20u, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, NULL, &g_sp.stats_stage) &&
             SUCCEEDED(ID3D11Device_CreateUnorderedAccessView(g_gfx.dev, (ID3D11Resource *)g_sp.stats, &u, &g_sp.stats_uav)) &&
             SUCCEEDED(ID3D11Device_CreateComputeShader(g_gfx.dev, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), NULL, &g_sp.cs)) &&
             make_buffer(16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, NULL, &g_sp.cs_cb) &&
             make_buffer(16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, NULL, &g_sp.cb_pick);
    }
    if (code) ID3D10Blob_Release(code);
    free(init);
    return ok;
}

void scrub_pick_close(void)
{
    scrub_pick_release_view();
    for (u32 k = 0; k < SP_TARGETS; k++) SP_RELEASE(g_sp.srv[k]), SP_RELEASE(g_sp.uav[k]), SP_RELEASE(g_sp.tex[k]);
    SP_RELEASE(g_sp.stats_uav), SP_RELEASE(g_sp.stats), SP_RELEASE(g_sp.stats_stage), SP_RELEASE(g_sp.stats_init);
    SP_RELEASE(g_sp.cs), SP_RELEASE(g_sp.cs_cb), SP_RELEASE(g_sp.cb_pick);
    if (g_sp.snap.srv) ID3D11ShaderResourceView_Release(g_sp.snap.srv);
    if (g_sp.snap.tex) ID3D11Texture2D_Release(g_sp.snap.tex);
    for (u32 i = 0; i < g_dss_n; i++) SP_RELEASE(g_dss[i].state);
    g_dss_n = 0;
    free(g_sp.sel);
    free(g_sp.info);
    memset(&g_sp, 0, sizeof g_sp);
    g_sp.ever = 1;
    g_scrub_pick_active = 0;
    g_scrub_arm_next = 0; /* a console that never consumed it (a multisampled target) stops checking once closed */
}

void scrub_pick_fail(const char *why)
{
    scrub_pick_close();
    g_sp.failed = 1; /* scrub_pick_hold asks for no other frame: it would fail the same way, once a frame for ever */
    port_log("scrub: %s; the Scrubber keeps its thumbnails\n", why);
}

int scrub_pick_failed(void) { return g_sp.failed; }

void scrub_pick_begin_frame(u32 w, u32 h)
{
    g_sp.ever = 1;
    if (!w || !h || !g_scrub_arm_next) return;
    g_scrub_arm_next = 0;
    if (g_sp.have || g_sp.armed) scrub_pick_close();
    g_sp.ever = 1, g_sp.failed = 0;
    g_sp.cw = w, g_sp.ch = h, g_sp.near_high = g_scrub_near_high;
    g_sp.vx = g_sp.vy = 0, g_sp.vw = g_gfx.frame_w, g_sp.vh = g_gfx.frame_h;
    g_sp.info = calloc(SCRUB_MAX_DRAWS, sizeof *g_sp.info);
    gfx_lock();
    if (!g_sp.info || !make_targets() || !make_stats()) {
        port_log("scrub: draw ids need a %ux%u canvas and its shaders\n", w, h);
        scrub_pick_fail("pixel picking could not be set up");
    } else {
        g_sp.armed = g_scrub_pick_active = 1;
        port_log("scrub: recording draw ids for one frame at %ux%u\n", w, h);
    }
    gfx_unlock();
}

void scrub_pick_set_view_rect(u32 x, u32 y, u32 w, u32 h)
{
    if (g_sp.armed && w && h) g_sp.vx = x, g_sp.vy = y, g_sp.vw = w, g_sp.vh = h;
}

u32 scrub_pick_add_draw(const ScrubDrawInfo *info)
{
    if (!g_sp.armed || g_sp.ndraw >= SCRUB_MAX_DRAWS - 1) return 0;
    ScrubDrawInfo *d = &g_sp.info[g_sp.ndraw];
    *d = *info;
    d->draw_id = ++g_sp.ndraw;
    return d->draw_id;
}

typedef struct Saved {
    ID3D11PixelShader *ps;
    ID3D11DepthStencilState *dss;
    ID3D11BlendState *blend;
    ID3D11RenderTargetView *rtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT];
    ID3D11DepthStencilView *dsv;
    ID3D11UnorderedAccessView *uav[SP_UAVS];
    UINT ref, mask, nrtv;
    FLOAT factor[4];
} Saved;
static Saved g_saved;
static int g_in_draw;

int scrub_pick_begin_draw(u32 id, ID3D11PixelShader *ps)
{
    ID3D11DeviceContext *c = g_gfx.ctx;
    ID3D11UnorderedAccessView *bind[SP_UAVS];
    UINT counts[SP_UAVS];
    ID3D11DepthStencilState *ro;
    u32 cb[4];
    if (!g_sp.armed || !id || !ps || g_in_draw) return 0;
    memset(&g_saved, 0, sizeof g_saved);
    ID3D11DeviceContext_OMGetDepthStencilState(c, &g_saved.dss, &g_saved.ref);
    ro = read_only(g_saved.dss);
    if (!ro) { /* Never let a companion draw write guest depth or stencil. */
        SP_RELEASE(g_saved.dss);
        return 0;
    }
    ID3D11DeviceContext_PSGetShader(c, &g_saved.ps, NULL, NULL);
    ID3D11DeviceContext_OMGetBlendState(c, &g_saved.blend, g_saved.factor, &g_saved.mask);
    ID3D11DeviceContext_OMGetRenderTargets(c, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, g_saved.rtv, &g_saved.dsv);
    ID3D11DeviceContext_OMGetRenderTargetsAndUnorderedAccessViews(c, 0, NULL, NULL, 0, SP_UAVS, g_saved.uav);
    cb[0] = id, cb[1] = (u32)g_sp.info[id-1].pass_type, cb[2] = g_sp.info[id-1].alpha_cut, cb[3] = 0;
    ID3D11DeviceContext_UpdateSubresource(c, (ID3D11Resource *)g_sp.cb_pick, 0, NULL, cb, 0, 0);
    bind[0] = g_saved.uav[0], bind[1] = g_saved.uav[1];
    for (u32 k = 0; k < SP_TARGETS; k++) bind[2 + k] = g_sp.uav[k];
    for (u32 k = 0; k < SP_UAVS; k++) counts[k] = ~0u;
    for (g_saved.nrtv = D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; g_saved.nrtv && !g_saved.rtv[g_saved.nrtv-1]; g_saved.nrtv--) {}
    ID3D11DeviceContext_OMSetBlendState(c, NULL, NULL, 0xffffffffu);
    ID3D11DeviceContext_OMSetDepthStencilState(c, ro, g_saved.ref);
    ID3D11DeviceContext_OMSetRenderTargetsAndUnorderedAccessViews(c, 0, NULL, g_saved.dsv, 0, SP_UAVS, bind, counts);
    ID3D11DeviceContext_PSSetConstantBuffers(c, 7, 1, &g_sp.cb_pick);
    ID3D11DeviceContext_PSSetShader(c, ps, NULL, 0);
    return g_in_draw = 1;
}

void scrub_pick_end_draw(void)
{
    ID3D11DeviceContext *c = g_gfx.ctx;
    ID3D11UnorderedAccessView *back[SP_UAVS] = {0};
    UINT counts[SP_UAVS], n = g_saved.nrtv, start = n;
    ID3D11Buffer *none = NULL;
    if (!g_in_draw) return;
    for (UINT i = 0; i < SP_UAVS; i++) counts[i] = ~0u;
    for (UINT i = start; i < 2; i++) back[i - start] = g_saved.uav[i];
    ID3D11DeviceContext_OMSetRenderTargetsAndUnorderedAccessViews(c, n, g_saved.rtv, g_saved.dsv, start, start < SP_UAVS ? SP_UAVS - start : 0, back, counts);
    ID3D11DeviceContext_OMSetDepthStencilState(c, g_saved.dss, g_saved.ref);
    ID3D11DeviceContext_OMSetBlendState(c, g_saved.blend, g_saved.factor, g_saved.mask);
    ID3D11DeviceContext_PSSetShader(c, g_saved.ps, NULL, 0);
    ID3D11DeviceContext_PSSetConstantBuffers(c, 7, 1, &none);
    SP_RELEASE(g_saved.ps), SP_RELEASE(g_saved.dss), SP_RELEASE(g_saved.blend), SP_RELEASE(g_saved.dsv);
    for (u32 i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; i++) SP_RELEASE(g_saved.rtv[i]);
    for (u32 i = 0; i < SP_UAVS; i++) SP_RELEASE(g_saved.uav[i]);
    g_in_draw = 0;
}

void scrub_pick_end_frame(void)
{
    if (!g_sp.armed) return;
    gfx_lock();
    g_sp.armed = g_scrub_pick_active = 0;
    if (gfx_tex_copy(&g_sp.snap, g_gfx.frame, g_gfx.frame_w, g_gfx.frame_h) && scrub_pick_stats()) {
        g_sp.have = 1;
        for (u32 i = 0; i < g_sp.ndraw && i < 64; i++) {
            const ScrubDrawInfo *d = &g_sp.info[i];
            port_log("scrub:   draw %u %s %u vtx, %u px, bbox %u,%u-%u,%u\n", d->draw_id, scrub_pass_name(d->pass_type), d->vtx_count, d->pixel_count,
                     d->bbox[0], d->bbox[1], d->bbox[2], d->bbox[3]);
        }
        port_log("scrub: frame recorded, %u draws, %ux%u (frame %ux%u)\n", g_sp.ndraw, g_sp.cw, g_sp.ch, g_gfx.frame_w, g_gfx.frame_h);
    } else {
        scrub_pick_fail("the frame's draw ids could not be read");
    }
    gfx_unlock();
}

int scrub_pick_has_frame(void) { return g_sp.have; }
void scrub_pick_frame_size(u32 *w, u32 *h) { *w = g_gfx.frame_w, *h = g_gfx.frame_h; }
