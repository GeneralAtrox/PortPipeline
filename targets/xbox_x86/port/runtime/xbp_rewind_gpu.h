/* Included from xbp_d3d_gpu.c. The renderer appends targets, never
 * replacing them. Keep their pixels on the GPU and trim future entries
 * when branching. MSAA resolves and native-size views are derived. */
#include "xbp_rewind_internal.h"

typedef struct RwGpu {
    ID3D11Texture2D *frame, *back, *depth, *off[32];
    unsigned count;
    Scanout scanout;
} RwGpu;
static RwGpu s_gpu[RW_TOTAL];

static int net_surface_shape(RwState *s, ID3D11Texture2D *src, D3D11_TEXTURE2D_DESC *shape)
{
    D3D11_TEXTURE2D_DESC d;
    if (s->failed || !src) return 0;
    ID3D11Texture2D_GetDesc(src, &d);
    if (d.SampleDesc.Count != 1 || d.ArraySize != 1 || d.MipLevels != 1) return s->failed = 1, 0;
    RW(d.Width); RW(d.Height); RW(d.Format);
    *shape = d;
    return 1;
}

/* A repair may reuse a matching local render target. Never compare host
 * resource pointers, row padding or an unresolved multisampled image. */
static void net_surface(RwState *s, ID3D11Texture2D *src)
{
    D3D11_TEXTURE2D_DESC d;
    D3D11_MAPPED_SUBRESOURCE map;
    ID3D11Texture2D *copy = NULL;
    if (!net_surface_shape(s, src, &d)) return;
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = d.MiscFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &copy))) { s->failed = 1; return; }
    ID3D11DeviceContext_CopyResource(g_gfx.ctx, (ID3D11Resource *)copy, (ID3D11Resource *)src);
    if (SUCCEEDED(ID3D11DeviceContext_Map(g_gfx.ctx, (ID3D11Resource *)copy, 0, D3D11_MAP_READ, 0, &map))) {
        if (map.RowPitch < d.Width * 4u) s->failed = 1;
        for (UINT y = 0; !s->failed && y < d.Height; ++y)
            rw_bytes(s, (u8 *)map.pData + y * map.RowPitch, d.Width * 4u);
        ID3D11DeviceContext_Unmap(g_gfx.ctx, (ID3D11Resource *)copy, 0);
    } else s->failed = 1;
    ID3D11Texture2D_Release(copy);
}

void xbp_net_gpu(RwState *s)
{
    gfx_lock();
    if (s_back.ms) s->failed = 1;
    /* With a camera per seat the pictures differ by design, and the next frame draws them anew. An offscreen target is
     * the same for all seats and lasts, so its pixels always count. */
    RW(xbp_local.seat_view);
    if (xbp_local.seat_view) {
        D3D11_TEXTURE2D_DESC d;
        net_surface_shape(s, s_back.resolved, &d);
        net_surface_shape(s, s_ds, &d);
    } else {
        net_surface(s, s_back.resolved);
        net_surface(s, s_ds);
    }
    for (unsigned i = 0; i < 32 && s_targets[i].surface; ++i) {
        RW(s_targets[i].surface);
        if (s_targets[i].color.ms) s->failed = 1;
        net_surface(s, s_targets[i].color.resolved);
    }
    gfx_unlock();
}

static void release_image(ID3D11Texture2D **p)
{
    if (*p) ID3D11Texture2D_Release(*p);
    *p = NULL;
}

void rw_gpu_drop(unsigned slot)
{
    RwGpu *g = &s_gpu[slot];
    release_image(&g->frame);
    release_image(&g->back);
    release_image(&g->depth);
    for (unsigned i = 0; i < g->count; ++i) release_image(&g->off[i]);
    g->count = 0;
    g->scanout.valid = 0;
}

static void drop_target(unsigned i)
{
    ColorSurface *c = &s_targets[i].color;
    if (c->native_rtv) ID3D11RenderTargetView_Release(c->native_rtv);
    if (c->native_srv) ID3D11ShaderResourceView_Release(c->native_srv);
    ID3D11RenderTargetView_Release(c->rtv);
    ID3D11ShaderResourceView_Release(c->srv);
    release_image(&c->native);
    release_image(&c->ms);
    release_image(&c->resolved);
    memset(&s_targets[i], 0, sizeof s_targets[i]);
}

static void trim_targets(unsigned count)
{
    for (unsigned i = count; i < 32 && s_targets[i].surface; ++i) drop_target(i);
}

/* A Scrubber preview goes to and fro: targets made after the checkpoint are set aside, not released, so the live table
 * is whole again before every load. What the replay made in their place goes. */
static HostTarget aside[32];
static void preview_targets(unsigned count)
{
    unsigned whole = s_gpu[RW_PREVIEW].count;
    for (unsigned i = 0; i < 32; ++i) {
        if ((aside[i].surface || i >= whole) && s_targets[i].surface) drop_target(i);
        if (aside[i].surface) s_targets[i] = aside[i];
    }
    memset(aside, 0, sizeof aside);
    for (unsigned i = count; i < whole; ++i) {
        aside[i] = s_targets[i];
        memset(&s_targets[i], 0, sizeof s_targets[i]);
    }
}

/* Keep the original targets alive until cold replay is verified. */
static HostTarget previous[32];
void rw_gpu_branch(int rollback)
{
    gfx_lock();
    if (rollback) {
        trim_targets(0);
        memcpy(s_targets, previous, sizeof previous);
    } else {
        HostTarget current[32];
        memcpy(current, s_targets, sizeof current);
        memcpy(s_targets, previous, sizeof previous);
        trim_targets(0);
        memcpy(s_targets, current, sizeof current);
    }
    memset(previous, 0, sizeof previous);
    gfx_unlock();
}

static void pixels(RwState *s, ID3D11Texture2D **copy, ID3D11Texture2D *live)
{
    if (s->failed || !live) return;
    if (!s->load && !*copy) {
        D3D11_TEXTURE2D_DESC d;
        ID3D11Texture2D_GetDesc(live, &d);
        s->extra += (u64)d.Width * d.Height * d.ArraySize * d.SampleDesc.Count * 4;
        if (s->extra > rewind_budget() || FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, copy))) {
            s->failed = 1;
            return;
        }
    }
    ID3D11DeviceContext_CopyResource(g_gfx.ctx, (ID3D11Resource *)(s->load ? live : *copy),
                                     (ID3D11Resource *)(s->load ? *copy : live));
}

static void surface(RwState *s, ID3D11Texture2D **copy, ColorSurface *c)
{
    pixels(s, copy, c->ms ? c->ms : c->resolved);
    if (s->load && c->ms) c->dirty = 1;
}

void rw_gpu(RwState *s)
{
    RwGpu *g = &s_gpu[s->slot];
    if (s->slot == RW_BOOT && !s->load) return;
    gfx_lock();
    if (!s_ok || !g_gfx.frame) {
        s->failed = 1;
        gfx_unlock();
        return;
    }
    if (s->load) {
        ID3D11ShaderResourceView *none[8] = {NULL};
        ID3D11DeviceContext_OMSetRenderTargets(g_gfx.ctx, 0, NULL, NULL);
        ID3D11DeviceContext_PSSetShaderResources(g_gfx.ctx, 0, 8, none);
        s_scanout.valid = 0;
        xbp_d3d_dirty_reset();
        s_vpos = RING_V;
        s_ipos = RING_I;
        rw_texture_clear();
        if (s->slot == RW_BOOT) {
            if (xbp_state_loading) trim_targets(0); /* replay crossed a relaunch */
            else memcpy(previous, s_targets, sizeof previous);
            memset(s_targets, 0, sizeof s_targets);
            gfx_unlock();
            xbp_gpu_clear(0xF3u, 0xFF000000u, 1.0f, 0);
            return;
        }
        if (g_scrub_replaying) preview_targets(g->count);
        else trim_targets(g->count);
    } else {
        while (g->count < 32 && s_targets[g->count].surface) ++g->count;
    }
    /* Preserve a separate frame only when the back cannot reproduce it (video, local overlays,
     * resize, or a checkpoint outside Swap). Never downsample the guest-readable front buffer. */
    if (!s->load) {
        g->scanout = s_scanout;
        if (g->scanout.width != g_gfx.draw_w || g->scanout.height != g_gfx.draw_h) g->scanout.valid = 0;
    }
    if (!g->scanout.valid) pixels(s, &g->frame, g_gfx.frame);
    surface(s, &g->back, &s_back);
    if (s->load && !s->failed && g->scanout.valid) {
        if (!g_gfx.draw_rtv || g->scanout.width != g_gfx.draw_w || g->scanout.height != g_gfx.draw_h) s->failed = 1;
        else {
            s_scanout = g->scanout;
            composite_frame(s_scanout.rect, 0);
        }
    }
    pixels(s, &g->depth, s_ds);
    for (unsigned i = 0; i < g->count; ++i) surface(s, &g->off[i], &s_targets[i].color);
    gfx_unlock();
}
