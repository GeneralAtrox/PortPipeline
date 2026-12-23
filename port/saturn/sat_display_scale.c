/* Scale after the Saturn has composed its layers. Hand the base its original
 * dot coordinates for overlays, even when the submitted texture is larger.
 * For a sharp enlargement only pixels straddling a texel edge interpolate: at a whole scale that is none (nearest),
 * at any other one pixel at each dot's edge. */
#include <stdlib.h>
#include <string.h>
#include "sat.h"
#include "sat_vdp.h"
#include "sat_display.h"
#include "present.h"
#include "present_cpu.h"

static const char shader[] =
    "Texture2D source : register(t0); SamplerState linearClamp : register(s0);\n"
    "struct V { float4 pos : SV_Position; float2 uv : TEXCOORD; };\n"
    "V vs_main(uint i : SV_VertexID) { V o; o.uv = float2(i << 1 & 2, i & 2);"
    " o.pos = float4(o.uv * float2(2,-2) + float2(-1,1),0,1); return o; }\n"
    "float4 ps_main(V i) : SV_Target { uint w,h; source.GetDimensions(w,h);"
    " float2 size = float2(w,h), p = i.uv * size, k = max(1.0 / fwidth(p), 1.0), c = frac(p) - 0.5, r = 0.5 - 0.5 / k;"
    /* k output pixels a dot: the dot's own colour over its middle, and the last output pixel before its edge (the
       outer 1/k of it) moved onto the texel edge in proportion, so only the pixel that straddles an edge mixes */
    " float2 uv = (floor(p) + 0.5 + (c - clamp(c, -r, r)) * k) / size;"
    " return float4(source.SampleLevel(linearClamp,uv,0).rgb,0); }";

typedef struct Surface {
    ID3D11Texture2D *tex;
    ID3D11ShaderResourceView *srv;
    ID3D11RenderTargetView *rtv;
    u32 w, h;
} Surface;
static Surface input, target, staging;
static ID3D11VertexShader *vs;
static ID3D11PixelShader *ps;
static ID3D11SamplerState *sampler;
static int failed;

static void drop(Surface *s)
{
    if (s->rtv) ID3D11RenderTargetView_Release(s->rtv);
    if (s->srv) ID3D11ShaderResourceView_Release(s->srv);
    if (s->tex) ID3D11Texture2D_Release(s->tex);
    memset(s, 0, sizeof *s);
}

void sat_display_release(void)
{
    drop(&input);
    drop(&target);
    drop(&staging);
    if (vs) ID3D11VertexShader_Release(vs);
    if (ps) ID3D11PixelShader_Release(ps);
    if (sampler) ID3D11SamplerState_Release(sampler);
    vs = NULL, ps = NULL, sampler = NULL, failed = 0;
}

static int make(Surface *s, u32 w, u32 h)
{
    ID3D11Device *dev = g_gfx.dev;
    D3D11_TEXTURE2D_DESC d = {0};
    if (s->tex && s->w == w && s->h == h) return 1;
    drop(s);
    if (!w || !h || w > 16384u || h > 16384u) return 0;
    d.Width = w, d.Height = h, d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
    d.Format = s == &input ? DXGI_FORMAT_B8G8R8A8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
    if (s == &staging) d.Usage = D3D11_USAGE_STAGING, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    else d.BindFlags = s == &target ? D3D11_BIND_RENDER_TARGET : D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(ID3D11Device_CreateTexture2D(dev, &d, NULL, &s->tex))) return 0;
    if (s == &input && FAILED(ID3D11Device_CreateShaderResourceView(dev, (ID3D11Resource *)s->tex, NULL, &s->srv))) return 0;
    if (s == &target && FAILED(ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)s->tex, NULL, &s->rtv))) return 0;
    s->w = w, s->h = h;
    return 1;
}

static int pipeline(void)
{
    D3D11_SAMPLER_DESC d = {0};
    if (sampler) return 1;
    if (!gfx_shaders(shader, "saturn_scale", &vs, &ps)) return 0;
    d.Filter = sat_display.sharp ? D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT : D3D11_FILTER_MIN_MAG_MIP_POINT;
    d.AddressU = d.AddressV = d.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    return SUCCEEDED(ID3D11Device_CreateSamplerState(g_gfx.dev, &d, &sampler));
}

/* In integer mode keep complete scanlines. A smaller viewport inside the
 * target leaves equal borders, retaining the base's 4:3 pixel correction. */
static int scale(const u32 *px, ID3D11Texture2D *tex, u32 w, u32 h, u32 tw, u32 th, u32 lines)
{
    ID3D11DeviceContext *cx = g_gfx.ctx;
    ID3D11ShaderResourceView *srv = NULL, *none = NULL;
    D3D11_VIEWPORT vp = {0, 0, (FLOAT)tw, (FLOAT)th, 0, 1};
    if (!pipeline() || !make(&target, tw, th)) return 0;
    if (tex) {
        if (FAILED(ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)tex, NULL, &srv))) return 0;
    } else {
        if (!make(&input, w, h)) return 0;
        ID3D11DeviceContext_UpdateSubresource(cx, (ID3D11Resource *)input.tex, 0, NULL, px, w * 4u, 0);
        srv = input.srv;
    }
    if (!sat_display.sharp && th >= lines && th % lines && !sat_text_wanted() && !sat_text_mark()) {
        static const FLOAT black[4] = {0};
        ID3D11DeviceContext_ClearRenderTargetView(cx, target.rtv, black);
        vp.Height = (FLOAT)(th / lines * lines);
        vp.Width = (FLOAT)tw * vp.Height / (FLOAT)th;
        vp.TopLeftX = ((FLOAT)tw - vp.Width) * 0.5f;
        vp.TopLeftY = (FLOAT)((th % lines) / 2u);
    }
    ID3D11DeviceContext_OMSetRenderTargets(cx, 1, &target.rtv, NULL);
    ID3D11DeviceContext_RSSetViewports(cx, 1, &vp);
    ID3D11DeviceContext_RSSetState(cx, NULL);
    ID3D11DeviceContext_OMSetBlendState(cx, NULL, NULL, 0xffffffffu);
    ID3D11DeviceContext_IASetInputLayout(cx, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(cx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(cx, vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(cx, ps, NULL, 0);
    ID3D11DeviceContext_PSSetSamplers(cx, 0, 1, &sampler);
    ID3D11DeviceContext_PSSetShaderResources(cx, 0, 1, &srv);
    ID3D11DeviceContext_Draw(cx, 3, 0);
    ID3D11DeviceContext_PSSetShaderResources(cx, 0, 1, &none);
    ID3D11DeviceContext_OMSetRenderTargets(cx, 0, NULL, NULL);
    if (tex) ID3D11ShaderResourceView_Release(srv);
    return 1;
}

/* the width of a w-dot picture whose sw-dot 4:3 screen is tw wide, rounded to the nearest dot: the frame's own width
 * (2133 for 320 of 384 is 2560, where truncating gave 2559 and the presenter stretched it by one dot) */
u32 sat_display_wide_w(u32 tw, u32 w, u32 sw) { return w == sw ? tw : (tw * w + sw / 2u) / sw; }

int sat_display_post(const u32 *px, void *texture, u32 w, u32 h, u32 sw, u32 vb)
{
    u32 tw, th;
    /* The base mixes a marked panel in its own shader. Pass through so its
     * per-dot alpha survives, and never move an overlay relative to the art. A GPU picture carries no marks. */
    if (sat_panel_on && sat_panel_frame() && !texture) return 0;
    if (failed || !g_gfx.dev || !sw || !h || !sat_display_target(sw, h, &tw, &th)) return 0;
    tw = sat_display_wide_w(tw, w, sw);
    if (tw != target.w || th != target.h)
        port_log("display: internal picture %ux%u, output %ux%u, %s\n", tw, th, g_gfx.out_w, g_gfx.out_h,
                 sat_display.sharp ? "sharp-bilinear" : "integer");
    gfx_lock();
    int ok = scale(px, texture, w, h, tw, th, h);
    gfx_unlock();
    if (!ok) {
        failed = 1;
        port_log("display: cannot scale to %ux%u, keeping the original picture\n", tw, th);
        return 0;
    }
    cpu_present_post_gpu(target.tex, tw, th, w, h, vb, sw);
    return 1;
}

/* Read the synchronous presenter's actual RGBA target, after its overlays.
 * Include the outside border that present_show adds to the swap chain. */
int sat_display_png(const char *path, u32 *w, u32 *h)
{
    D3D11_MAPPED_SUBRESOURCE map;
    ID3D11DeviceContext *cx = g_gfx.ctx;
    u32 ow = g_gfx.out_w, oh = g_gfx.out_h, fw = g_gfx.frame_w, fh = g_gfx.frame_h;
    u32 ox = g_gfx.frame_x, oy = g_gfx.frame_y;
    if (!g_gfx.frame || ow > 16384 || oh > 16384 || ox + fw > ow || oy + fh > oh || !make(&staging, fw, fh)) return 0;
    u32 *out = (u32 *)calloc((size_t)ow * oh, sizeof *out);
    if (!out) return 0;
    ID3D11DeviceContext_CopyResource(cx, (ID3D11Resource *)staging.tex, (ID3D11Resource *)g_gfx.frame);
    if (FAILED(ID3D11DeviceContext_Map(cx, (ID3D11Resource *)staging.tex, 0, D3D11_MAP_READ, 0, &map))) {
        free(out);
        return 0;
    }
    for (u32 y = 0; y < fh; y++) {
        const u8 *src = (const u8 *)map.pData + (size_t)y * map.RowPitch;
        u32 *dst = out + (oy + y) * ow + ox;
        for (u32 x = 0; x < fw; x++, src += 4)
            dst[x] = (u32)src[0] << 16 | (u32)src[1] << 8 | src[2];
    }
    ID3D11DeviceContext_Unmap(cx, (ID3D11Resource *)staging.tex, 0);
    int ok = sat_png_write(path, out, ow, oh);
    free(out);
    if (ok) *w = ow, *h = oh;
    return ok;
}
