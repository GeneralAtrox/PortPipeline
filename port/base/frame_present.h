/* Included by scene_dump.c. Queue native GPU frames in submission order. */
#include "present.h"

typedef struct FrameCopy {
    ID3D11Texture2D *stage;
    ID3D11CommandList *list; /* the downsample of staging.source into it, recorded once */
} FrameCopy;
static struct {
    FrameCopy guest[FRAME_STAGES]; /* from head: mapped for the worker, then pending on the GPU, then free */
    unsigned head, mapped, pending;
    int posted;
    ID3D11Resource *source; /* what the lists sample. They hold it, so its address is not reused meanwhile */
    ID3D11Texture2D *thumb;
    ID3D11RenderTargetView *rt;
    ID3D11DeviceContext *record;
    ID3D11VertexShader *vs;
    ID3D11PixelShader *ps;
} staging;

#define FRAME_DROP(p) do { if (p) (p)->lpVtbl->Release(p); (p) = NULL; } while (0)
/* The caller unmaps in order, under gfx_lock. At shutdown the context may be gone; the textures go anyway. */
static void capture_unmap(unsigned done)
{
    for (; done && staging.mapped; --done, --staging.mapped) {
        if (g_gfx.ctx) ID3D11DeviceContext_Unmap(g_gfx.ctx, (ID3D11Resource *)staging.guest[staging.head].stage, 0);
        staging.head = (staging.head + 1) % FRAME_STAGES;
    }
}

static void capture_lists_drop(void)
{
    for (int i = 0; i < FRAME_STAGES; ++i) FRAME_DROP(staging.guest[i].list);
    staging.source = NULL;
}

static void capture_release(void)
{
    capture_unmap(staging.mapped);
    capture_lists_drop();
    for (int i = 0; i < FRAME_STAGES; ++i) FRAME_DROP(staging.guest[i].stage);
    FRAME_DROP(staging.rt);
    FRAME_DROP(staging.thumb);
    FRAME_DROP(staging.vs);
    FRAME_DROP(staging.ps);
    FRAME_DROP(staging.record);
    memset(&staging, 0, sizeof staging);
}

static int capture_init(void)
{
    static const char shader[] =
        "Texture2D src:register(t0);"
        "float4 vs_main(uint i:SV_VertexID):SV_Position{"
        "return float4(float2((i<<1)&2,i&2)*float2(2,-2)+float2(-1,1),0,1);}"
        "float4 ps_main(float4 p:SV_Position):SV_Target{"
        "uint w,h;src.GetDimensions(w,h);"
        "return float4(src.Load(int3(p.xy*float2(w,h)/float2(320,180),0)).rgb,1);}";
    D3D11_TEXTURE2D_DESC d = {THUMB_W, THUMB_H, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0},
                              D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ID3D11Device *dev = g_gfx.dev;
    if (gfx_shaders(shader, "frame_present", &staging.vs, &staging.ps) &&
        SUCCEEDED(ID3D11Device_CreateTexture2D(dev, &d, NULL, &staging.thumb)) &&
        SUCCEEDED(ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)staging.thumb, NULL, &staging.rt)) &&
        SUCCEEDED(ID3D11Device_CreateDeferredContext(dev, 0, &staging.record))) return 1;
    capture_release();
    return 0;
}

#undef FRAME_DROP

static int capture_record(FrameCopy *slot, ID3D11Resource *src)
{
    if (!slot->stage) {
        D3D11_TEXTURE2D_DESC d = {THUMB_W, THUMB_H, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0},
                                  D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
        if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &slot->stage))) return 0;
    }
    ID3D11DeviceContext *ctx = staging.record;
    ID3D11ShaderResourceView *view;
    D3D11_VIEWPORT vp = {0, 0, THUMB_W, THUMB_H, 0, 1};
    if (FAILED(ID3D11Device_CreateShaderResourceView(g_gfx.dev, src, NULL, &view))) return 0;
    ID3D11DeviceContext_OMSetRenderTargets(ctx, 1, &staging.rt, NULL);
    ID3D11DeviceContext_RSSetViewports(ctx, 1, &vp);
    ID3D11DeviceContext_IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(ctx, staging.vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(ctx, staging.ps, NULL, 0);
    ID3D11DeviceContext_PSSetShaderResources(ctx, 0, 1, &view);
    ID3D11DeviceContext_Draw(ctx, 3, 0);
    ID3D11DeviceContext_CopyResource(ctx, (ID3D11Resource *)slot->stage, (ID3D11Resource *)staging.thumb);
    ID3D11ShaderResourceView_Release(view);
    if (FAILED(ID3D11DeviceContext_FinishCommandList(ctx, FALSE, &slot->list))) return 0;
    staging.source = src;
    return 1;
}

static int capture_copy(FrameCopy *slot, ID3D11Resource *src)
{
    if (!src) return 0;
    if (src != staging.source) capture_lists_drop();
    if (!slot->list && !capture_record(slot, src)) return 0;
    ID3D11DeviceContext_ExecuteCommandList(g_gfx.ctx, slot->list, TRUE);
    return 1;
}

static FrameCopy *capture_free_slot(void)
{
    return &staging.guest[(staging.head + staging.mapped + staging.pending) % FRAME_STAGES];
}

/* How many frames the game may be ahead of the GPU. More hides a slow GPU frame but answers the player later, so it is
 * a developer's choice for timing runs: PORT_F6_GPU_AHEAD=2 (the default), 3 or 4. */
static unsigned capture_ahead(void)
{
    static unsigned ahead;
    if (!ahead) {
        char v[4];
        DWORD n = GetEnvironmentVariableA("PORT_F6_GPU_AHEAD", v, sizeof v);
        ahead = n == 1 && v[0] >= '0' + FRAME_AHEAD && v[0] <= '0' + FRAME_AHEAD_MAX ? (unsigned)(v[0] - '0') : FRAME_AHEAD;
        port_log("f6 history: the game may be %u frames ahead of the GPU%s\n", ahead,
                 n && (n != 1 || v[0] != (char)('0' + ahead)) ? " (PORT_F6_GPU_AHEAD is not 2, 3 or 4)" : "");
    }
    return ahead;
}

/* Keep two guest frames in flight, up to capture_ahead while the GPU is late. Past
 * that the queue waits on the oldest copy, so no submission is silently skipped.
 * The game thread maps and unmaps. The worker only reads the mapped pixels. */
static void capture_submit(void *source)
{
    gfx_lock();
    if (frame_display && g_gfx.frame && (staging.record || capture_init())) {
        ID3D11Resource *src = source ? source : (void *)g_gfx.frame;
        /* CPU presenter with a GPU-composed frame. Its window thread
         * may still be displaying an older post at scene_dump_poll. */
        staging.posted = capture_copy(capture_free_slot(), src);
    }
    gfx_unlock();
}

static int capture_peek(int i, u32 *pixels)
{
    if (!gfx_try_lock()) return 0;
    D3D11_MAPPED_SUBRESOURCE map = {0};
    ID3D11Resource *r = (ID3D11Resource *)staging.guest[i].stage;
    int ok = ((unsigned)i + 2*FRAME_STAGES - staging.head - staging.mapped) % FRAME_STAGES < staging.pending &&
             SUCCEEDED(ID3D11DeviceContext_Map(g_gfx.ctx, r, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &map));
    if (ok) {
        for (unsigned y = 0; y < THUMB_H; ++y)
            memcpy(pixels + y*THUMB_W, (u8 *)map.pData + y*map.RowPitch, THUMB_W*4);
        ID3D11DeviceContext_Unmap(g_gfx.ctx, r, 0);
    }
    gfx_unlock();
    return ok;
}

static int capture_map(FrameView *view, UINT flags)
{
    D3D11_MAPPED_SUBRESOURCE map = {0};
    int i = (int)((staging.head + staging.mapped) % FRAME_STAGES);
    HRESULT hr = ID3D11DeviceContext_Map(g_gfx.ctx, (ID3D11Resource *)staging.guest[i].stage, 0, D3D11_MAP_READ, flags, &map);
    if (SUCCEEDED(hr)) {
        *view = (FrameView){i, map.RowPitch, map.pData};
        ++staging.mapped, --staging.pending;
        return 1;
    }
    /* A lost device: give the slot up, once no mapped one is ahead of it. */
    if (hr != DXGI_ERROR_WAS_STILL_DRAWING && !staging.mapped)
        staging.head = (staging.head + 1) % FRAME_STAGES, --staging.pending;
    return 0;
}

static unsigned capture_poll(int *submitted, FrameView view[2], unsigned done)
{
    unsigned n = 0, ahead = capture_ahead();
    gfx_lock();
    capture_unmap(done);
    if (submitted) {
        FrameCopy *slot = capture_free_slot();
        *submitted = -1;
        if (staging.posted || (g_gfx.frame && (staging.record || capture_init()) &&
            capture_copy(slot, (ID3D11Resource *)g_gfx.frame))) {
            *submitted = (int)(slot - staging.guest);
            ++staging.pending;
        }
        staging.posted = 0;
    }
    while (n < 2 && staging.pending >= (submitted ? 3u : 1u)) {
        int wait = !submitted || (!n && (staging.pending > ahead ||
                                        staging.mapped + staging.pending == FRAME_STAGES));
        if (!capture_map(&view[n], wait ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT)) break;
        ++n;
    }
    /* Late: start the queued work now, as a blocking map would. A frame that is not presented starts nothing itself, and
     * several started together also finish together. */
    if (submitted && staging.pending >= 3) ID3D11DeviceContext_Flush(g_gfx.ctx);
    gfx_unlock();
    return n;
}

static unsigned capture_room(unsigned done)
{
    if (done) {
        gfx_lock();
        capture_unmap(done);
        gfx_unlock();
    }
    return FRAME_STAGES - staging.mapped - staging.pending;
}

static void capture_reset(void)
{
    gfx_lock();
    capture_release();
    gfx_unlock();
}

static const FrameDisplay live_display = {capture_submit, capture_poll, capture_room, capture_peek, capture_reset};
