/* A native game's captured frame (Copy agent prompt; base/frame_capture.h): what the base can say of a frame it did not draw.
 * The Direct3D 11 state the game left bound when it handed the frame over (its targets, viewport, blending, depth, its
 * textures), the game's own records and pictures if it gives them (PgNativeGame.frame_capture), and the finished picture.
 * The base sees no draw calls here: the game makes them on its own device.
 *
 * Nearest existing: targets/n64_mips/port/runtime/n64_fcap.c (records each draw, as that kit makes them itself). */
#include <string.h>
#include "native_game.h"
#include "frame_capture.h"

static void targets(void)
{
    ID3D11RenderTargetView *rtv[4] = {0};
    ID3D11DepthStencilView *dsv = NULL;
    ID3D11DeviceContext_OMGetRenderTargets(g_gfx.ctx, 4, rtv, &dsv);
    for (u32 i = 0; i < 4; i++) {
        ID3D11Resource *res = NULL;
        ID3D11Texture2D *tex = NULL;
        D3D11_TEXTURE2D_DESC d;
        if (!rtv[i]) continue;
        ID3D11RenderTargetView_GetResource(rtv[i], &res);
        if (SUCCEEDED(ID3D11Resource_QueryInterface(res, &IID_ID3D11Texture2D, (void **)&tex))) {
            ID3D11Texture2D_GetDesc(tex, &d);
            fcap_rec("\"k\":\"target\",\"slot\":%u,\"size\":[%u,%u],\"format\":%u,\"samples\":%u,\"frame\":%d,\"depth\":%d", i, d.Width, d.Height,
                     (u32)d.Format, d.SampleDesc.Count, tex == g_gfx.frame, dsv != NULL);
            ID3D11Texture2D_Release(tex);
        }
        ID3D11Resource_Release(res);
        ID3D11RenderTargetView_Release(rtv[i]);
    }
    if (dsv) ID3D11DepthStencilView_Release(dsv);
}

static void textures(void)
{
    ID3D11ShaderResourceView *srv[16] = {0};
    ID3D11DeviceContext_PSGetShaderResources(g_gfx.ctx, 0, 16, srv);
    for (u32 i = 0; i < 16; i++) {
        D3D11_SHADER_RESOURCE_VIEW_DESC v;
        ID3D11Resource *res = NULL;
        ID3D11Texture2D *tex = NULL;
        D3D11_TEXTURE2D_DESC d;
        if (!srv[i]) continue;
        memset(&d, 0, sizeof d);
        ID3D11ShaderResourceView_GetDesc(srv[i], &v);
        ID3D11ShaderResourceView_GetResource(srv[i], &res);
        if (SUCCEEDED(ID3D11Resource_QueryInterface(res, &IID_ID3D11Texture2D, (void **)&tex))) {
            ID3D11Texture2D_GetDesc(tex, &d);
            ID3D11Texture2D_Release(tex);
        }
        fcap_rec("\"k\":\"texture\",\"slot\":%u,\"dimension\":%u,\"size\":[%u,%u],\"levels\":%u,\"format\":%u", i, (u32)v.ViewDimension, d.Width,
                 d.Height, d.MipLevels, (u32)v.Format);
        ID3D11Resource_Release(res);
        ID3D11ShaderResourceView_Release(srv[i]);
    }
}

static void states(void)
{
    D3D11_VIEWPORT vp[1];
    UINT n = 1, mask = 0, ref = 0;
    FLOAT factor[4];
    ID3D11BlendState *blend = NULL;
    ID3D11DepthStencilState *depth = NULL;
    D3D11_BLEND_DESC b;
    D3D11_DEPTH_STENCIL_DESC z;
    memset(vp, 0, sizeof vp), memset(&b, 0, sizeof b), memset(&z, 0, sizeof z);
    ID3D11DeviceContext_RSGetViewports(g_gfx.ctx, &n, vp);
    ID3D11DeviceContext_OMGetBlendState(g_gfx.ctx, &blend, factor, &mask);
    ID3D11DeviceContext_OMGetDepthStencilState(g_gfx.ctx, &depth, &ref);
    if (blend) ID3D11BlendState_GetDesc(blend, &b), ID3D11BlendState_Release(blend);
    if (depth) ID3D11DepthStencilState_GetDesc(depth, &z), ID3D11DepthStencilState_Release(depth);
    else z.DepthEnable = TRUE, z.DepthFunc = D3D11_COMPARISON_LESS; /* none bound: Direct3D's default */
    fcap_rec("\"k\":\"state\",\"viewport\":[%.6g,%.6g,%.6g,%.6g],\"blend\":{\"on\":%d,\"src\":%u,\"dst\":%u,\"op\":%u},"
             "\"depth\":{\"test\":%d,\"func\":%u}",
             n ? vp[0].TopLeftX : 0.0f, n ? vp[0].TopLeftY : 0.0f, n ? vp[0].Width : 0.0f, n ? vp[0].Height : 0.0f, b.RenderTarget[0].BlendEnable != 0,
             (u32)b.RenderTarget[0].SrcBlend, (u32)b.RenderTarget[0].DestBlend, (u32)b.RenderTarget[0].BlendOp, z.DepthEnable != 0, (u32)z.DepthFunc);
}

static void final_picture(const u8 *rgba, u32 w, u32 h, u32 pitch) { fcap_final_rgba(w, h, rgba, pitch); }

static void capture(void)
{
    targets();
    states();
    textures();
    if (pg_native_game.frame_capture) pg_native_game.frame_capture();
    fcap_rec("\"k\":\"present\",\"size\":[%u,%u],\"tick\":%u", g_gfx.frame_w, g_gfx.frame_h, pg_native_ticks());
    pg_native_read_frame(final_picture);
}

void pg_native_fcap_begin(void) { pg_native_fcap = capture; }
