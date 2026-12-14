/* A cached deferred list downsamples the frame, restoring the immediate
 * context's bindings afterward. Busy readbacks drop a sample, never wait. */
#include <string.h>
#include "present.h"
#include "frame_diag.h"

static const char shader[] =
    "Texture2D src : register(t0);"
    "float4 vs_main(uint i:SV_VertexID):SV_Position {"
    " return float4(float2((i<<1)&2,i&2)*float2(2,-2)+float2(-1,1),0,1); }"
    "float4 ps_main(float4 p:SV_Position):SV_Target {"
    " uint w,h; src.GetDimensions(w,h);"
    " return float4(src.Load(int3(p.xy*float2(w,h)/float2(320,180),0)).rgb,1); }";
static ID3D11VertexShader *vs;
static ID3D11PixelShader *ps;
static ID3D11Texture2D *thumb, *stage[3], *source;
static ID3D11RenderTargetView *target;
static ID3D11CommandList *list[3];
static int failed, head, pending;

void frame_gpu_reset(void) { head = pending = 0; }

#define DROP(p) do { if (p) (p)->lpVtbl->Release(p); (p) = NULL; } while (0)
void frame_gpu_release(void)
{
    for (int i = 0; i < 3; i++) {
        DROP(list[i]);
        DROP(stage[i]);
    }
    DROP(target);
    DROP(thumb);
    DROP(vs);
    DROP(ps);
    source = NULL;
    failed = 0;
    frame_gpu_reset();
}

static int create(void)
{
    D3D11_TEXTURE2D_DESC d = {0};
    ID3D11Device *dev = g_gfx.dev;
    d.Width = THUMB_W, d.Height = THUMB_H, d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (!gfx_shaders(shader, "frame_diag", &vs, &ps) ||
        FAILED(ID3D11Device_CreateTexture2D(dev, &d, NULL, &thumb)) ||
        FAILED(ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)thumb, NULL, &target))) return 0;
    d.Usage = D3D11_USAGE_STAGING, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ, d.BindFlags = 0;
    for (int i = 0; i < 3; i++)
        if (FAILED(ID3D11Device_CreateTexture2D(dev, &d, NULL, &stage[i]))) return 0;
    return 1;
}

static int commands(void)
{
    ID3D11DeviceContext *ctx = NULL;
    ID3D11ShaderResourceView *view = NULL;
    D3D11_VIEWPORT vp = {0, 0, THUMB_W, THUMB_H, 0, 1};
    HRESULT hr = ID3D11Device_CreateDeferredContext(g_gfx.dev, 0, &ctx);
    if (FAILED(hr)) return 0;
    hr = ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)g_gfx.frame, NULL, &view);
    for (int i = 0; i < 3 && SUCCEEDED(hr); i++) {
        DROP(list[i]);
        ID3D11DeviceContext_OMSetRenderTargets(ctx, 1, &target, NULL);
        ID3D11DeviceContext_RSSetViewports(ctx, 1, &vp);
        ID3D11DeviceContext_IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ID3D11DeviceContext_VSSetShader(ctx, vs, NULL, 0);
        ID3D11DeviceContext_PSSetShader(ctx, ps, NULL, 0);
        ID3D11DeviceContext_PSSetShaderResources(ctx, 0, 1, &view);
        ID3D11DeviceContext_Draw(ctx, 3, 0);
        ID3D11DeviceContext_CopyResource(ctx, (ID3D11Resource *)stage[i], (ID3D11Resource *)thumb);
        hr = ID3D11DeviceContext_FinishCommandList(ctx, FALSE, &list[i]);
    }
    DROP(view);
    DROP(ctx);
    source = g_gfx.frame;
    return SUCCEEDED(hr);
}

static HRESULT readback(int slot, u32 *rgba)
{
    D3D11_MAPPED_SUBRESOURCE map;
    ID3D11Resource *r = (ID3D11Resource *)stage[slot];
    HRESULT hr = ID3D11DeviceContext_Map(g_gfx.ctx, r, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &map);
    if (SUCCEEDED(hr)) {
        for (u32 y = 0; y < THUMB_H; y++)
            memcpy(rgba + y * THUMB_W, (u8 *)map.pData + y * map.RowPitch, THUMB_W * 4);
        ID3D11DeviceContext_Unmap(g_gfx.ctx, r, 0);
    }
    return hr;
}

/* After the kit has captured its BMP, pending N and N-1 are often ready.
 * Read them without consuming either staging slot or waiting for the GPU. */
int frame_gpu_peek(int slot, u32 *rgba)
{
    if ((slot+3-head)%3 >= pending || !gfx_try_lock()) return 0;
    int ok = SUCCEEDED(readback(slot, rgba));
    gfx_unlock();
    return ok;
}

int frame_gpu_poll(int *submitted, u32 *rgba)
{
    int done = -1;
    *submitted = -1;
    if (!g_gfx.frame || failed || !gfx_try_lock()) return -1;
    if ((!thumb && !create()) || (source != g_gfx.frame && !commands())) {
        frame_gpu_release();
        failed = 1;
        port_log("scene: GPU thumbnails unavailable\n");
        gfx_unlock();
        return -1;
    }
    if (pending >= 2) {
        HRESULT hr = readback(head, rgba);
        if (SUCCEEDED(hr)) done = head;
        if (hr != DXGI_ERROR_WAS_STILL_DRAWING) head = (head + 1) % 3, pending--;
    }
    if (pending < 3) {
        *submitted = (head + pending++) % 3;
        ID3D11DeviceContext_ExecuteCommandList(g_gfx.ctx, list[*submitted], TRUE);
    }
    gfx_unlock();
    return done;
}
