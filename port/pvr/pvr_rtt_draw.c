/* Synchronous, guest-sized PowerVR texture target. A dependent draw, CPU read or
 * rewind checkpoint can follow immediately, even when no frame will be shown.
 * Nearest existing: pvr_read.c reads display pixels, after scaling and scanout. */
#include <string.h>
#include "pvr_pipeline.h"
#include "pvr_rtt.h"
#include "pvr_fcap.h"
#include "platform.h"

int g_pvr_rtt;

void pvr_target_clip(PvrTarget *t)
{
    if (t->x0 < g_pvr.clip[0]) t->x0 = g_pvr.clip[0];
    if (t->y0 < g_pvr.clip[1]) t->y0 = g_pvr.clip[1];
    if (t->x1 > g_pvr.clip[2]) t->x1 = g_pvr.clip[2];
    if (t->y1 > g_pvr.clip[3]) t->y1 = g_pvr.clip[3];
}

static int render_locked(const PvrPass *pass, const PvrTarget *t)
{
    ID3D11Device *dev = g_gfx.dev;
    ID3D11DeviceContext *cx = g_gfx.ctx;
    ID3D11Texture2D *color = NULL, *depth = NULL, *stage = NULL;
    ID3D11RenderTargetView *rtv = NULL;
    ID3D11DepthStencilView *dsv = NULL, *display_depth = g_pvr_dsv;
    D3D11_TEXTURE2D_DESC desc = {0};
    D3D11_MAPPED_SUBRESOURCE map;
    GfxState display = g_gfx;
    u32 clip[4];
    int ok = 0;
    memcpy(clip, g_pvr.clip, sizeof clip);
    if (!dev || !cx) return 0;
    desc.Width = t->x1 + 1u;
    desc.Height = t->y1 + 1u;
    desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (FAILED(ID3D11Device_CreateTexture2D(dev, &desc, NULL, &color)) ||
        FAILED(ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)color, NULL, &rtv))) goto done;

    g_gfx.draw = color;
    g_gfx.draw_rtv = rtv;
    g_gfx.draw_srv = NULL;
    g_gfx.draw_w = g_gfx.frame_w = desc.Width;
    g_gfx.draw_h = g_gfx.frame_h = desc.Height;
    g_gfx.wide_k = g_gfx.tall_k = 1.0f;
    g_gfx.ssaa = 0;
    desc.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    if (FAILED(ID3D11Device_CreateTexture2D(dev, &desc, NULL, &depth)) ||
        FAILED(ID3D11Device_CreateDepthStencilView(dev, (ID3D11Resource *)depth, NULL, &dsv))) goto done;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(ID3D11Device_CreateTexture2D(dev, &desc, NULL, &stage))) goto done;

    g_pvr_dsv = dsv;
    g_pvr_rtt = 1;
    pvr_set_clip(t->x0, t->y0, t->x1, t->y1);
    if (!pvr_draw_texture_scene(pass)) goto done;
    ID3D11DeviceContext_CopyResource(cx, (ID3D11Resource *)stage, (ID3D11Resource *)color);
    if (FAILED(ID3D11DeviceContext_Map(cx, (ID3D11Resource *)stage, 0, D3D11_MAP_READ, 0, &map))) goto done;
    ok = pvr_target_store(t, map.pData, map.RowPitch);
    ID3D11DeviceContext_Unmap(cx, (ID3D11Resource *)stage, 0);
done:
    g_pvr_rtt = 0;
    memcpy(g_pvr.clip, clip, sizeof clip);
    g_pvr_dsv = display_depth;
    g_gfx.draw = display.draw;
    g_gfx.draw_rtv = display.draw_rtv;
    g_gfx.draw_srv = display.draw_srv;
    g_gfx.draw_w = display.draw_w;
    g_gfx.draw_h = display.draw_h;
    g_gfx.frame_w = display.frame_w;
    g_gfx.frame_h = display.frame_h;
    g_gfx.wide_k = display.wide_k;
    g_gfx.tall_k = display.tall_k;
    g_gfx.ssaa = display.ssaa;
    if (stage) ID3D11Texture2D_Release(stage);
    if (dsv) ID3D11DepthStencilView_Release(dsv);
    if (depth) ID3D11Texture2D_Release(depth);
    if (rtv) ID3D11RenderTargetView_Release(rtv);
    if (color) ID3D11Texture2D_Release(color);
    return ok;
}

int pvr_render_texture(const PvrPass *pass, const PvrTarget *target)
{
    if (!pvr_target_valid(target)) return 0;
    port_vram_sync();
    gfx_lock();
    /* A frame capture can compare this producer with the consumer pack's VRAM.
     * Include full rows so stride padding is part of the comparison. */
    u32 at = target->sof & (PVRX_VRAM_SIZE - 1u), bytes = target->pitch * (target->y1 + 1u);
    char before[65], after[65];
    int trace = g_pvr_capture_request && bytes <= PVRX_VRAM_SIZE - at &&
                pvr_gpu_pack_sha256(pvr_vram() + at, bytes, before);
    int ok = render_locked(pass, target);
    if (trace && ok && pvr_gpu_pack_sha256(pvr_vram() + at, bytes, after))
        port_log("pvr: RTT vb=%u at=%06x bytes=%u mode=%u pitch=%u clip=%u,%u-%u,%u lists=%u,%u,%u,%u,%u before=%s after=%s\n",
                 port_vblank_count(), at, bytes, target->ctrl & 7u, target->pitch, target->x0, target->y0,
                 target->x1, target->y1, pass->end[0] - pass->start[0], pass->end[1] - pass->start[1],
                 pass->end[2] - pass->start[2], pass->end[3] - pass->start[3], pass->end[4] - pass->start[4], before, after);
    gfx_unlock();
    if (!ok) port_log("pvr: texture render failed at %08x, mode %u, pitch %u\n",
                      target->sof, target->ctrl & 7u, target->pitch);
    return ok;
}
