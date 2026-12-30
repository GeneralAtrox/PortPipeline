/* The base owns frame and draw lifetimes. At the first render after each
 * resize, replace its frame alias with a separate PVR target if requested.
 * The resolve is complete before framebuffer reads, movies and captures. */
#include "gfx.h"
#include "dc_addons.h"

static u32 internal_w, internal_h, requested, active;
static double multiplier;
static ID3D11Texture2D *resolved, *msaa_draw; /* non-owning identity of the display MSAA target */

void dc_draw_configure(u32 w, u32 h, double factor, u32 samples)
{
    internal_w = w;
    internal_h = h;
    multiplier = factor;
    requested = samples;
}

void dc_display_release(void)
{
    if (resolved) ID3D11Texture2D_Release(resolved);
    resolved = msaa_draw = NULL;
    active = 0;
}

static int accepts(DXGI_FORMAT format, u32 count)
{
    UINT levels = 0;
    return SUCCEEDED(ID3D11Device_CheckMultisampleQualityLevels(g_gfx.dev, format, count, &levels)) && levels;
}

static int make_target(u32 w, u32 h, u32 samples)
{
    ID3D11Texture2D *draw = NULL;
    ID3D11RenderTargetView *rtv = NULL;
    ID3D11ShaderResourceView *srv = NULL;
    ID3D11Device *dev = g_gfx.dev;
    D3D11_TEXTURE2D_DESC d;
    if (samples == 1 && w == g_gfx.frame_w && h == g_gfx.frame_h) return 1;
    ID3D11Texture2D_GetDesc(g_gfx.frame, &d);
    if (samples > 1 && (!accepts(d.Format, samples) || !accepts(DXGI_FORMAT_D32_FLOAT_S8X24_UINT, samples)))
        return 0;
    d.Width = w;
    d.Height = h;
    d.SampleDesc.Count = samples;
    if (FAILED(ID3D11Device_CreateTexture2D(dev, &d, NULL, &draw))) return 0;
    if (FAILED(ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)draw, NULL, &rtv))) goto fail;
    if (w != g_gfx.frame_w || h != g_gfx.frame_h) {
        if (samples > 1) {
            d.SampleDesc.Count = 1;
            d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(ID3D11Device_CreateTexture2D(dev, &d, NULL, &resolved))) goto fail;
        }
        ID3D11Texture2D *source = resolved ? resolved : draw;
        if (!gfx_blit_ready() ||
            FAILED(ID3D11Device_CreateShaderResourceView(dev, (ID3D11Resource *)source, NULL, &srv))) goto fail;
    }
    g_gfx.draw_w = w;
    g_gfx.draw_h = h;
    g_gfx.draw = draw;
    g_gfx.draw_rtv = rtv;
    g_gfx.draw_srv = srv;
    active = samples;
    if (samples > 1) msaa_draw = draw;
    port_log("gfx: PVR %ux%u, %u sample(s), frame %ux%u\n", w, h, samples, g_gfx.frame_w, g_gfx.frame_h);
    return 1;
fail:
    if (rtv) ID3D11RenderTargetView_Release(rtv);
    ID3D11Texture2D_Release(draw);
    dc_display_release();
    return 0;
}

void dc_draw_lock(void)
{
    gfx_lock();
    if (!requested || !g_gfx.frame || g_gfx.draw != g_gfx.frame) return;
    dc_display_release();
    u32 w = internal_w ? internal_w : (u32)(g_gfx.frame_w * multiplier + 0.5);
    u32 h = internal_h ? internal_h : (u32)(g_gfx.frame_h * multiplier + 0.5);
    for (u32 n = requested; n && w && h && w <= 16384 && h <= 16384; n >>= 1) {
        if (make_target(w, h, n)) return;
        port_log("gfx: cannot allocate PVR %ux%u at %u sample(s)\n", w, h, n);
    }
    port_log("gfx: internal resolution unavailable, using the frame directly\n");
    requested = 0;
}

static void resolve(ID3D11DeviceContext *cx, ID3D11Resource *dst)
{
    ID3D11DeviceContext_ResolveSubresource(cx, dst, 0, (ID3D11Resource *)g_gfx.draw, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
}

void dc_draw_resolve(void)
{
    if (!active || g_gfx.draw == g_gfx.frame) {
        gfx_resolve();
        return;
    }
    if (active > 1) resolve(g_gfx.ctx, (ID3D11Resource *)(resolved ? resolved : g_gfx.frame));
    if (g_gfx.draw_srv) gfx_blit(g_gfx.draw_srv);
}

/* PVR depth must match the colour sample count. The per-pixel autosort
 * pass reads a single-sample Texture2D snapshot of the opaque target. */
HRESULT dc_draw_texture(ID3D11Device *dev, const D3D11_TEXTURE2D_DESC *desc,
                        const D3D11_SUBRESOURCE_DATA *data, ID3D11Texture2D **out)
{
    D3D11_TEXTURE2D_DESC d = *desc;
    if (active > 1 && g_gfx.draw == msaa_draw) {
        if (d.BindFlags == D3D11_BIND_DEPTH_STENCIL) d.SampleDesc.Count = active;
        if (d.BindFlags == D3D11_BIND_SHADER_RESOURCE && d.SampleDesc.Count > 1) d.SampleDesc.Count = 1;
    }
    return ID3D11Device_CreateTexture2D(dev, &d, data, out);
}

void dc_draw_copy(ID3D11DeviceContext *cx, ID3D11Resource *dst, ID3D11Resource *src)
{
    if (active > 1 && src == (ID3D11Resource *)msaa_draw) resolve(cx, dst);
    else ID3D11DeviceContext_CopyResource(cx, dst, src);
}

HRESULT dc_draw_raster(ID3D11Device *dev, const D3D11_RASTERIZER_DESC *desc, ID3D11RasterizerState **out)
{
    D3D11_RASTERIZER_DESC d = *desc;
    if (active > 1) d.MultisampleEnable = TRUE;
    return ID3D11Device_CreateRasterizerState(dev, &d, out);
}
