/* A second EFB for display. The guest's 1x texture copies, depth peeks and capture stream
 * always use the primary target. The display pass consumes the same batched render state. */
#include <string.h>
#include "gc_gx_display.h"
#include "gc_gx_texstore.h"
#include "gc_gx_interp.h"
#include "base.h"

GxProjectionFn gx_proj_hook;
typedef struct Overlay {
    u32 owner;
    GxOverlayDrawFn draw;
    void *ctx;
} Overlay;
static Overlay overlays[32];
unsigned gx_overlay_count;
GxOverlayFn gx_overlay_hook;
GxDrawSkipFn gx_draw_skip_hook;
static void *skip_ctx;
static int skip_display;
static GxSpanFn span_draw;
int gx_display_span;
static int pillarbox;
static u32 proj_owner, span_owner, skip_owner;
static u32 scale = 1, fixed_w, fixed_h, requested_samples = 1, samples;
static u32 last_w, last_h, last_samples;
static f32 xscale, yscale;
static ID3D11Texture2D *color, *resolve;
static ID3D11RenderTargetView *logic;
static ID3D11RenderTargetView *standby;
static ID3D11ShaderResourceView *srv;
ID3D11RenderTargetView *gx_display_rt;
ID3D11DepthStencilView *gx_display_depth;

/* Only change the horizontal focal length. Off-axis perspective projections
 * retain their optical centre. Ortho passes use a narrower viewport instead. */
void gx_hor_plus(const f32 in[6], u32 ortho, f32 out[6])
{
    if (!ortho) out[0] = in[0] / g_gfx.wide_k;
}

static void between_remove(u32 owner);
#include "gc_gx_layers.h"

void gx_display_configure(u32 k, u32 msaa)
{
    gx_display_size(k, 0, 0, msaa);
}

void gx_display_size(u32 k, u32 w, u32 h, u32 msaa)
{
    scale = k <= 4 ? k : 1;
    fixed_w = w;
    fixed_h = h;
    requested_samples = msaa == 2 || msaa == 4 ? msaa : 1;
}

#define DROP(T, v) do { if (v) T##_Release(v); v = NULL; } while (0)
/* Mirror the cache's EFB slots only for presentation. The normal GPU copies
 * still supply readbacks, tile writeback, hashes and the native geometry pass. */
#include "gc_rewind_gpu.h"
static DisplayCopy copies[64];
ID3D11ShaderResourceView *gx_display_maps[8];
static ID3D11ShaderResourceView *native[8], *mirrored[8];
static int substituted;
/* Only copies produced after a mid-frame fork belong to this mirror. */
static u64 fork_copies;
static int forked;

static void drop_copy(DisplayCopy *copy)
{
    gx_surface_give(&copy->tex, &copy->view);
}

#include "gc_gx_between.h"

/* Returns the rectangle in the display's pixels */
static D3D11_BOX copy_surface(DisplayCopy *copy, ID3D11Texture2D *source, const D3D11_BOX *rect)
{
    D3D11_BOX box = {(u32)((f32)rect->left * xscale + 0.5f), (u32)((f32)rect->top * yscale + 0.5f), 0,
                     (u32)((f32)rect->right * xscale + 0.5f), (u32)((f32)rect->bottom * yscale + 0.5f), 1};
    u32 w = box.right - box.left, h = box.bottom - box.top;
    /* With a fractional widescreen scale, moving the rectangle by one native
     * pixel can resize only its mirror. Rebind even if the native SRV survives. */
    if (copy->tex && (copy->shared || copy->w != w || copy->h != h || gx_surface_held(copy->view))) {
        gx_submit_invalidate();
        drop_copy(copy);
    }
    if (!w || !h) return box; /* subpixel copy: bind the native SRV */
    copy->shared = 0;
    if (!copy->tex) {
        if (!gx_surface_take(w, h, 1, &copy->tex, &copy->view)) return box;
        copy->w = w, copy->h = h;
    }
    if (resolve) ID3D11DeviceContext_ResolveSubresource(g_gfx.ctx, (ID3D11Resource *)resolve, 0,
                                                       (ID3D11Resource *)source, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
    ID3D11DeviceContext_CopySubresourceRegion(g_gfx.ctx, (ID3D11Resource *)copy->tex, 0, 0, 0, 0,
                                             (ID3D11Resource *)(resolve ? resolve : source), 0, &box);
    return box;
}

void gx_display_copy(u32 slot, const D3D11_BOX *rect)
{
    if (slot >= _countof(copies) || (forked && !gx_scene_hook)) return;
    gx_submit_sync(); /* pending draws belong in this copy, or sample the slot's last one */
    fork_copies &= ~(1ull << slot);
    D3D11_BOX box = copy_surface(copies + slot, color, rect);
    gx_interp_copy(copies[slot].view, &box);
    fork_copies |= 1ull << slot;
    if (collecting) {
        copy_surface(between_copies + slot, between_color, rect);
        between_mask |= 1ull << slot;
    }
}

ID3D11ShaderResourceView *gx_display_map(u32 slot)
{
    if (slot >= _countof(copies) || (forked && !(fork_copies & (1ull << slot)))) return NULL;
    return copies[slot].view;
}

void gx_display_bind(ID3D11ShaderResourceView *const primary[8])
{
    substituted = 0;
    for (u32 i = 0; i < 8; i++) {
        native[i] = primary[i];
        mirrored[i] = gx_display_maps[i] ? gx_display_maps[i] : native[i];
        if (gx_display_maps[i]) substituted = 1;
    }
}

static void release_targets(void)
{
    gx_pass_drop();
    gx_interp_drop();
    between_release();
    substituted = 0;
    memset(gx_display_maps, 0, sizeof gx_display_maps);
    for (u32 i = 0; i < _countof(copies); i++) drop_copy(copies + i);
    DROP(ID3D11ShaderResourceView, srv);
    DROP(ID3D11RenderTargetView, logic);
    DROP(ID3D11RenderTargetView, gx_display_rt);
    DROP(ID3D11DepthStencilView, gx_display_depth);
    DROP(ID3D11Texture2D, resolve);
    DROP(ID3D11Texture2D, color);
}

static int create(u32 w, u32 h)
{
    ID3D11Device *dev = g_gfx.dev;
    ID3D11Texture2D *depth = NULL;
    D3D11_TEXTURE2D_DESC d = {0};
    D3D11_RENDER_TARGET_VIEW_DESC v = {0};
    D3D11_SHADER_RESOURCE_VIEW_DESC s = {DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_SRV_DIMENSION_TEXTURE2D, {{0, 1}}};
    UINT q = 0;
    if (samples > 1 && (FAILED(ID3D11Device_CheckMultisampleQualityLevels(dev, s.Format, samples, &q)) || !q ||
        FAILED(ID3D11Device_CheckMultisampleQualityLevels(dev, DXGI_FORMAT_D24_UNORM_S8_UINT, samples, &q)) || !q)) return 0;
    d.Width = w, d.Height = h, d.MipLevels = d.ArraySize = 1, d.SampleDesc.Count = samples;
    d.Format = DXGI_FORMAT_D24_UNORM_S8_UINT, d.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    if (FAILED(ID3D11Device_CreateTexture2D(dev, &d, NULL, &depth))) return 0;
    HRESULT hr = ID3D11Device_CreateDepthStencilView(dev, (ID3D11Resource *)depth, NULL, &gx_display_depth);
    ID3D11Texture2D_Release(depth);
    if (FAILED(hr)) return 0;
    d.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    v.Format = s.Format;
    v.ViewDimension = samples > 1 ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
    if (FAILED(ID3D11Device_CreateTexture2D(dev, &d, NULL, &color)) ||
        FAILED(ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)color, &v, &gx_display_rt))) return 0;
    v.Format = DXGI_FORMAT_R8G8B8A8_UINT;
    if (gx_logic_rtv && FAILED(ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)color, &v, &logic))) return 0;
    d.SampleDesc.Count = 1;
    if (samples > 1 && FAILED(ID3D11Device_CreateTexture2D(dev, &d, NULL, &resolve))) return 0;
    return SUCCEEDED(ID3D11Device_CreateShaderResourceView(dev, (ID3D11Resource *)(resolve ? resolve : color), &s, &srv));
}

int gx_display_pending(void)
{
    return gx_display_rt || standby || gx_interp_wanted() || gx_proj_hook || gx_draw_skip_hook || gx_scene_hook || scale != 1 || requested_samples > 1;
}

/* Called at startup and at the XFB boundary after the menu picks for the next frame. */
static void prepare_targets(void)
{
    f32 wide = gx_proj_hook && g_gfx.wide_k > 1 ? g_gfx.wide_k : 1;
    u32 w = scale ? (u32)(GX_EFB_W * wide * (f32)scale + 0.5f) : fixed_w ? fixed_w : g_gfx.out_w;
    u32 h = scale ? GX_EFB_H * scale : fixed_h ? fixed_h : g_gfx.out_h;
    if (!w || !h) return;
    if (w > 16384u) w = 16384u;
    if (h > 16384u) h = 16384u;
    if (wide == 1 && w == GX_EFB_W && h == GX_EFB_H && requested_samples == 1 && !gx_draw_skip_hook && !gx_scene_hook &&
        !gx_interp_wanted()) {
        if (color) release_targets();
        last_w = 0;
        return;
    }
    /* Cache the request, including a failed allocation. Retrying a rejected
     * target on every XFB would discard the fallback frame after frame. */
    if (last_w == w && last_h == h && last_samples == requested_samples) return;
    last_w = w, last_h = h, last_samples = samples = requested_samples;
    release_targets();
    while (!create(w, h)) {
        release_targets();
        port_log("gx: cannot allocate display EFB %ux%u, %ux MSAA, falling back\n", w, h, samples);
        if (samples > 1) samples = 1;
        else if (w > GX_EFB_W || h > GX_EFB_H) {
            w = w > 1 ? w / 2 : 1;
            h = h > 1 ? h / 2 : 1;
        } else return;
    }
    xscale = (f32)w / GX_EFB_W;
    yscale = (f32)h / GX_EFB_H;
    const float black[4] = {0};
    ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx, gx_display_rt, black);
    ID3D11DeviceContext_ClearDepthStencilView(g_gfx.ctx, gx_display_depth, D3D11_CLEAR_DEPTH, 1, 0);
    port_log("gx: display EFB %ux%u, %ux MSAA\n", w, h, samples);
}

/* At native size the two passes would be identical up to the first
 * suppressed draw. Keep the allocation, but avoid redrawing the whole game.
 * A scene kept for in-between frames needs its display draws from the first. */
void gx_display_begin(void)
{
    if (standby) gx_display_rt = standby, standby = NULL;
    prepare_targets();
    collecting = requested = moved = showing = filtered = 0;
    forked = 0;
    fork_copies = 0;
    if ((gx_draw_skip_hook || gx_scene_hook) && gx_display_rt && !(gx_proj_hook && g_gfx.wide_k > 1) && !resolve && xscale == 1 && yscale == 1 &&
        !gx_interp_wanted())
        standby = gx_display_rt, gx_display_rt = NULL;
}

void gx_display_rect(D3D11_VIEWPORT *vp, D3D11_RECT *sc)
{
    vp->TopLeftX *= xscale, vp->Width *= xscale;
    vp->TopLeftY *= yscale, vp->Height *= yscale;
    if (sc) {
        sc->left = (LONG)((f32)sc->left * xscale), sc->right = (LONG)((f32)sc->right * xscale);
        sc->top = (LONG)((f32)sc->top * yscale), sc->bottom = (LONG)((f32)sc->bottom * yscale);
    }
}

/* A scene-wide pass may sample a display EFB, a solid fill or a full
 * near-plane effects texture. Keep partial atlas entries on the HUD. */
static int screen_quad(const GxVtx *v, u32 n)
{
    if (n != 4) return 0;
    /* Perspective fades can sit just behind the near plane. Require a
     * constant-depth layer without depth writes and with all four corners. */
    f32 w = v[0].pos[3];
    if (!(w > 0) || (!g_gx.xf[0x1026] && (g_gx.bp[0x40] & 16u))) return 0;
    u32 stages = (g_gx.bp[0] >> 10 & 15u) + 1u;
    for (u32 i = 0; i < stages; ++i) {
        u32 order = g_gx.bp[0x28 + i / 2] >> ((i & 1u) * 12);
        u32 map = order & 7u, coord = order >> 3 & 7u;
        if (!(order & 0x40u) || (gx_tex_solid & (1u << map)) || gx_display_maps[map]) continue;
        /* Screen-space effects drawn as perspective strips can also come
         * from RAM, with no corresponding EFB cache entry. */
        if (g_gx.xf[0x1026] || !(g_gx.bp[0x41] & 1u)) return 0;
        for (u32 j = 0; j < n; ++j) {
            const f32 *uv = v[j].uv[coord];
            if (uv[2] != 1 || uv[0] != (v[j].pos[0] > 0 ? 1.f : 0.f) ||
                uv[1] != (v[j].pos[1] < 0 ? 1.f : 0.f)) return 0;
        }
    }
    u32 corners = 0;
    for (u32 i = 0; i < n; ++i) {
        f32 x = v[i].pos[0], y = v[i].pos[1];
        if (v[i].pos[3] != w || (x > -0.99f * w && x < 0.99f * w) || (y > -0.99f * w && y < 0.99f * w)) return 0;
        if (v[i].pos[2] != v[0].pos[2] || memcmp(v[i].col, v[0].col, sizeof v[i].col)) return 0;
        corners |= 1u << ((x > 0 ? 1 : 0) | (y > 0 ? 2 : 0));
    }
    return corners == 15;
}

/* SA2B parks the pickup queue just outside the 640-wide HUD. Hor+
 * otherwise reveals several overlapping drives in the right margin.
 * The cards and their depth backings share a narrow perspective layer.
 * Keep their original viewport and scissor as they slide into view. */
static int pickup_layer(const GxVtx *v, u32 n)
{
    if (n != 4 || g_gx.xf[0x1026] || v[0].pos[3] < 1 || v[0].pos[3] > 1.03f ||
        strcmp(gc_game_id, "GSBJ8P")) return 0;
    f32 w = v[0].pos[3];
    for (u32 i = 0; i < n; ++i)
        if (v[i].pos[3] != w || v[i].pos[0] < 0 || v[i].pos[1] > -0.68f * w ||
            v[i].pos[1] < -0.85f * w) return 0;
    return 1;
}

/* Batch only compatible scissors. */
void gx_display_prepare(const GxVtx *v, u32 count, u64 key)
{
    if (!gx_display_rt && !standby) return;
    int wide = gx_proj_hook && g_gfx.wide_k > 1;
    int ortho = wide && g_gx.xf[0x1026];
    gx_display_span = (wide && gx_proj_hook == gx_hor_plus && screen_quad(v, count)) ||
                      (ortho && span_draw && span_draw(v, count));
    int clip = ortho && !gx_display_span;
    /* The centred viewport already applies the Hor+ scale. */
    if (wide && gx_proj_hook == gx_hor_plus && pickup_layer(v, count)) clip = gx_display_span = 1;
    int skip = gx_draw_skip_hook && gx_draw_skip_hook(key, v, count, skip_ctx);
    /* A filtered card will be replaced by an overlay at the XFB boundary.
     * Keep the complete image for both fields in this case. */
    if (skip) {
        filtered = 1;
        gx_interp_break("an add-on draws over the picture");
    }
    GxScenePass pass = {0};
    if (gx_scene_hook && !skip) pass = gx_scene_hook(key, v, count);
    skip |= pass.skip;
    gx_scene_edit = pass.edit;
    if ((skip || pass.insert || pass.edit || requested) && standby) {
        ID3D11Resource *depth;
        gx_submit_invalidate();
        ID3D11DepthStencilView_GetResource(gx_display_depth, &depth);
        ID3D11DeviceContext_CopyResource(g_gfx.ctx, depth, (ID3D11Resource *)g_gxd.depth);
        ID3D11Resource_Release(depth);
        ID3D11DeviceContext_CopyResource(g_gfx.ctx, (ID3D11Resource *)color, (ID3D11Resource *)g_gxd.efb);
        memset(gx_display_maps, 0, sizeof gx_display_maps);
        forked = 1;
        gx_display_rt = standby;
        standby = NULL;
    }
    if (requested && !collecting) between_begin();
    if (pass.insert) {
        gx_submit_invalidate();
        gx_interp_break("an add-on drew into the picture");
        pass.insert();
    }
    if (clip != pillarbox || skip != skip_display) gx_submit_flush();
    skip_display = skip;
    pillarbox = clip;
}

ID3D11RenderTargetView *gx_display_target(int bitwise, int between, ID3D11DepthStencilView **depth)
{
    *depth = between ? gx_between_depth : gx_display_depth;
    return between ? bitwise ? between_logic : gx_between_rt : bitwise ? logic : gx_display_rt;
}

void gx_display_draw(const GxVtx *vertices, u32 n, const GxPipeline *state, const u32 *words, u32 serial,
                     const D3D11_VIEWPORT *view, const D3D11_RECT *sc)
{
    if (skip_display) return;
    GxPacket p = {*state, *view, *sc, 0, n, 0, (u8)(state->rt == gx_logic_rtv), 0};
    if (pillarbox && gx_proj_hook == gx_hor_plus) {
        /* Keep sub-viewports and their scissors on one centred HUD canvas. */
        const f32 mid = GX_EFB_W * 0.5f, k = g_gfx.wide_k;
        p.view.TopLeftX = mid + (p.view.TopLeftX - mid) / k;
        p.view.Width /= k;
        gx_display_rect(&p.view, NULL);
        p.box.left = (LONG)((mid + ((f32)sc->left - mid) / k) * xscale + 0.5f);
        p.box.right = (LONG)((mid + ((f32)sc->right - mid) / k) * xscale + 0.5f);
        p.box.top = (LONG)((f32)sc->top * yscale + 0.5f);
        p.box.bottom = (LONG)((f32)sc->bottom * yscale + 0.5f);
    } else {
        if (pillarbox) {
            f32 centre = view->TopLeftX + view->Width * 0.5f;
            f32 left = (f32)sc->left > view->TopLeftX ? (f32)sc->left : view->TopLeftX;
            f32 right = (f32)sc->right < view->TopLeftX + view->Width ? (f32)sc->right : view->TopLeftX + view->Width;
            p.box.left = (LONG)(centre + (left - centre) / g_gfx.wide_k + 0.5f);
            p.box.right = (LONG)(centre + (right - centre) / g_gfx.wide_k + 0.5f);
            if (p.box.left >= p.box.right) return;
        }
        gx_display_rect(&p.view, &p.box);
    }
    if (substituted) {
        memcpy(p.state.srv, mirrored, sizeof mirrored);
        for (u32 i = 0; i < 8; i++) p.mirrors |= (u8)((mirrored[i] != native[i]) << i);
    }
    gx_interp_draw(&p, words, serial, vertices);
    gx_pass_add(&p, words, serial, vertices, collecting ? between_vertices(vertices, n) : NULL);
}

ID3D11ShaderResourceView *gx_display_resolve(void)
{
    if (resolve) ID3D11DeviceContext_ResolveSubresource(g_gfx.ctx, (ID3D11Resource *)resolve, 0,
                                                       (ID3D11Resource *)(showing ? between_color : color), 0, DXGI_FORMAT_R8G8B8A8_UNORM);
    return showing && !resolve ? between_srv : srv;
}

DisplayCopy *gx_rewind_display(ID3D11Texture2D **surface, int invalidate)
{
    *surface = color;
    if (invalidate) {
        gx_interp_drop();
        substituted = 0;
        memset(gx_display_maps, 0, sizeof gx_display_maps);
    }
    return copies;
}
