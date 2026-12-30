/* Host surfaces and their texture aliases, private to xbp_d3d_gpu.c. */
typedef struct HostTarget {
    u32 surface, texture;
    ColorSurface color;
    int full;
} HostTarget;
static HostTarget s_targets[32];
static ID3D11Texture2D *s_depth_sample;
static ID3D11ShaderResourceView *s_depth_srv;

static ID3D11ShaderResourceView *depth_srv(const XbpTexHead *tex)
{
    const XbpTexInfo *sample = &tex->t;
    XbpTexInfo depth;
    if (!g_xd.zs || !tex->ok || sample->fmt != 0x2Eu ||
        !xbp_tex_info(g_xd.zs, &depth) || sample->data != depth.data ||
        sample->w != s_w || sample->h != s_h) return NULL;
    if (s_back.ms && !s_depth_srv) return make_depth_sample(&s_depth_sample, &s_depth_srv) ? s_depth_srv : NULL;
    if (!s_depth_srv) {
        D3D11_TEXTURE2D_DESC desc;
        D3D11_SHADER_RESOURCE_VIEW_DESC view = {0};
        ID3D11Texture2D_GetDesc(s_ds, &desc);
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &desc, NULL, &s_depth_sample))) return NULL;
        view.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        view.Texture2D.MipLevels = 1;
        if (FAILED(ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)s_depth_sample, &view, &s_depth_srv))) {
            ID3D11Texture2D_Release(s_depth_sample);
            s_depth_sample = NULL;
        }
    }
    return s_depth_srv;
}

static int make_color(ColorSurface *out, u32 w, u32 h, u32 samples)
{
    ColorSurface c = {0};
    D3D11_TEXTURE2D_DESC t = {0};
    t.Width = w, t.Height = h, t.MipLevels = 1, t.ArraySize = 1;
    t.Format = DXGI_FORMAT_R8G8B8A8_UNORM, t.SampleDesc.Count = 1;
    t.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &t, NULL, &c.resolved))) return 0;
    if (FAILED(ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)c.resolved, NULL, &c.srv))) goto fail;
    if (samples > 1) {
        t.SampleDesc.Count = samples;
        t.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &t, NULL, &c.ms))) goto fail;
    }
    if (FAILED(ID3D11Device_CreateRenderTargetView(g_gfx.dev, (ID3D11Resource *)(c.ms ? c.ms : c.resolved), NULL, &c.rtv))) goto fail;
    *out = c;
    return 1;
fail:
    if (c.ms) ID3D11Texture2D_Release(c.ms);
    if (c.srv) ID3D11ShaderResourceView_Release(c.srv);
    ID3D11Texture2D_Release(c.resolved);
    return 0;
}

static HostTarget *offscreen(u32 surface, int create)
{
    XbpTexInfo info;
    HostTarget *t = NULL;
    if (!surface) return NULL;
    for (u32 i = 0; i < 32u; ++i) {
        if (s_targets[i].surface == surface) return &s_targets[i];
        if (!s_targets[i].surface) { t = &s_targets[i]; break; }
    }
    if (!create || !t || !xbp_tex_info(surface, &info) || xbp_res_type(surface) != XR_SURF) return NULL;
    t->full = info.w == s_w && info.h == s_h;
    if (!make_color(&t->color, t->full ? s_width : info.w, t->full ? s_height : info.h, t->full ? s_samples : 1)) return NULL;
    t->surface = surface, t->texture = rd32(surface + 20u);
    port_log("d3d: offscreen target %08x texture %08x (%ux%u)\n", surface, t->texture, info.w, info.h);
    return t;
}

static int full_size(u32 surface)
{
    if (surface == g_xd.backbuffer) return 1;
    HostTarget *t = offscreen(surface, 0);
    return t && t->full;
}

static ID3D11ShaderResourceView *offscreen_srv(const XbpTexHead *tex, int *composite)
{
    const XbpTexInfo *sample = &tex->t;
    if (!tex->ok) return NULL;
    for (u32 i = 0; i < 32u && s_targets[i].surface; ++i) {
        HostTarget *t = &s_targets[i];
        XbpTexInfo surface;
        if (t->surface == g_xd.rt) continue;
        /* The surface's Data word rules out nearly every target: only a match is decoded. */
        if (t->texture == tex->res || (sample->data && sample->data == (rd32(t->surface + 4u) & XBP_RAM_MASK) &&
            xbp_tex_info(t->surface, &surface) && sample->w == surface.w && sample->h == surface.h)) {
            if (t->full) *composite = 1;
            if (t->color.ms && t->color.dirty) {
                gfx_lock();
                resolve_color(&t->color);
                gfx_unlock();
            }
            return t->color.srv;
        }
    }
    return NULL;
}

static ColorSurface *target_color(u32 surface, int create)
{
    if (surface == g_xd.backbuffer) return &s_back;
    HostTarget *t = offscreen(surface, create);
    return t ? &t->color : NULL;
}

/* GetBackBuffer(-1) reads scanout. Undo any bars added by present,
 * keeping the guest dimensions and MSAA layout of a normal colour target. */
int xbp_gpu_front(u32 surface)
{
    ID3D11ShaderResourceView *view = NULL;
    u32 r[4];
    if (!s_ok || !g_gfx.frame || !surface) return 0;
    gfx_lock();
    ColorSurface *dst = target_color(surface, 1);
    gfx_screen_rect(g_gfx.frame_w, g_gfx.frame_h, xbp_display.horplus ? 1 : g_gfx.wide_k,
                    xbp_display.horplus ? 1 : g_gfx.tall_k, r);
    if (dst && r[2] && r[3] && SUCCEEDED(ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)g_gfx.frame, NULL, &view))) {
        float sx = (float)s_width / r[2], sy = (float)s_height / r[3];
        D3D11_VIEWPORT vp = {-sx * r[0], -sy * r[1], sx * g_gfx.frame_w, sy * g_gfx.frame_h, 0, 1};
        blit_view(dst->rtv, view, vp, s_bvs, s_bps, NULL);
        if (dst == &s_back) s_scanout.valid = 0;
        dst->dirty = 1;
        ID3D11ShaderResourceView_Release(view);
        gfx_unlock();
        return 1;
    }
    gfx_unlock();
    return 0;
}

static ID3D11RenderTargetView *render_target(void)
{
    ColorSurface *c = target_color(g_xd.rt, 1);
    if (!c) return NULL;
    if (c == &s_back) s_scanout.valid = 0;
    c->dirty = 1;
    return c->rtv;
}

static ID3D11DepthStencilView *depth_target(void)
{
    return g_xd.zs && full_size(g_xd.rt) ? s_dsv : NULL;
}

static ID3D11Resource *target_resource(u32 surface, int create)
{
    ColorSurface *c = target_color(surface, create);
    if (!c) return NULL;
    ID3D11Texture2D *native = full_size(surface) ? native_color(c) : c->resolved;
    if (native) ID3D11Texture2D_AddRef(native);
    return (ID3D11Resource *)native;
}

typedef struct CopyRegion {
    D3D11_BOX box;
    u32 x, y;
} CopyRegion;

static CopyRegion copy_region(u32 rect, u32 point, const XbpTexInfo *from)
{
    CopyRegion region = {{0, 0, 0, from->w, from->h, 1}, 0, 0};
    if (rect) {
        region.box.left = rd32(rect);
        region.box.top = rd32(rect + 4u);
        region.box.right = rd32(rect + 8u);
        region.box.bottom = rd32(rect + 12u);
    }
    region.x = point ? rd32(point) : region.box.left;
    region.y = point ? rd32(point + 4u) : region.box.top;
    return region;
}

/* Copy between rendered colour surfaces, including a back-buffer copy used as a texture. */
static int copy_rects(u32 source, u32 rects, u32 count, u32 dest, u32 points)
{
    ID3D11Resource *src, *dst;
    ID3D11ShaderResourceView *none[4] = {NULL};
    XbpTexInfo from, to;
    if (!s_ok || !source || !dest || source == dest || !xbp_tex_info(source, &from) || !xbp_tex_info(dest, &to)) return 0;
    if (g_xbp_passes_on) xbp_passes_copy(source, dest);
    /* Avoid a downsample/upscale round trip for whole display copies. */
    if (!rects && !points && xbp_display_surface(source) && to.w == s_w && to.h == s_h) {
        gfx_lock();
        ColorSurface *a = target_color(source, 0), *b = target_color(dest, 1);
        if (a && b) {
            resolve_color(a);
            blit(b->rtv, a->srv, s_width, s_height, s_bvs, s_bps);
            b->dirty = 1;
        }
        gfx_unlock();
        return a && b;
    }
    if (!rects) count = 1;
    if (!count || count > XBP_RAM_SIZE / 16u || (rects && !xbp_ram(rects, count * 16u)) ||
        (points && !xbp_ram(points, count * 8u))) return 0;
    for (u32 i = 0; i < count; i++) {
        CopyRegion r = copy_region(rects ? rects + i * 16u : 0, points ? points + i * 8u : 0, &from);
        const D3D11_BOX *b = &r.box;
        if (b->left >= b->right || b->top >= b->bottom || b->right > from.w || b->bottom > from.h ||
            r.x > to.w || r.y > to.h || b->right - b->left > to.w - r.x || b->bottom - b->top > to.h - r.y) return 0;
    }
    gfx_lock();
    src = target_resource(source, 0);
    dst = src ? target_resource(dest, 1) : NULL;
    if (src && dst) {
        ID3D11DeviceContext_PSSetShaderResources(g_gfx.ctx, 0, 4, none);
        ID3D11DeviceContext_OMSetRenderTargets(g_gfx.ctx, 0, NULL, NULL);
        s_bound_rtv = NULL, s_bound_dsv = NULL;
        memset(s_bound_srv, 0, sizeof s_bound_srv);
        for (u32 i = 0; i < count; i++) {
            CopyRegion r = copy_region(rects ? rects + i * 16u : 0, points ? points + i * 8u : 0, &from);
            ID3D11DeviceContext_CopySubresourceRegion(g_gfx.ctx, dst, 0, r.x, r.y, 0, src, 0, &r.box);
        }
    }
    int good = src && dst;
    if (good && full_size(dest) && enhanced_target()) {
        if (!s_copy_ps) good = 0;
        else {
            ColorSurface *color = target_color(dest, 0);
            blit(color->rtv, color->native_srv ? color->native_srv : color->srv, s_width, s_height, s_copy_vs, s_copy_ps);
            color->dirty = 1;
        }
    }
    if (dst) ID3D11Resource_Release(dst);
    if (src) ID3D11Resource_Release(src);
    gfx_unlock();
    return good;
}

int xbp_gpu_copy_rects(u32 source, u32 rects, u32 count, u32 dest, u32 points)
{
    XBP_DRAW_TIME(1);
    if (dest == g_xd.backbuffer) s_scanout.valid = 0;
    int ok = copy_rects(source, rects, count, dest, points);
    XBP_DRAW_TIME(0);
    return ok;
}

/* The overlay's picture (xbp_d3d_overlay.c), drawn over the presented frame as the NV2A's video scaler does at
 * scan-out. r is the frame's rectangle in the draw target; the destination is in guest pixels (the whole frame when
 * empty or past it), and a source rectangle inside the surface is scaled onto it, clipped by the scissor. */
static void draw_overlay(const u32 *r)
{
    ID3D11DeviceContext *c = g_gfx.ctx;
    ID3D11ShaderResourceView *none[1] = {NULL};
    ID3D11Resource *res = NULL;
    D3D11_TEXTURE2D_DESC td;
    D3D11_VIEWPORT vp;
    D3D11_RECT clip;
    u32 box[4], src[4];
    ID3D11ShaderResourceView *view = (ID3D11ShaderResourceView *)xbp_overlay_view(box, src);
    static ID3D11RasterizerState *rs;
    if (!view) return;
    s_scanout.valid = 0;
    if (!rs) {
        D3D11_RASTERIZER_DESC d = {D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0.0f, 0.0f, TRUE, TRUE, FALSE, FALSE};
        if (FAILED(ID3D11Device_CreateRasterizerState(g_gfx.dev, &d, &rs))) return;
    }
    int whole = box[0] >= box[2] || box[1] >= box[3] || box[2] > s_w || box[3] > s_h;
    vp.TopLeftX = whole ? 0.0f : (f32)box[0], vp.TopLeftY = whole ? 0.0f : (f32)box[1];
    vp.Width = whole ? (f32)s_w : (f32)(box[2] - box[0]), vp.Height = whole ? (f32)s_h : (f32)(box[3] - box[1]);
    vp.MinDepth = 0, vp.MaxDepth = 1;
    scale_view(&vp);
    if (xbp_display.horplus) fit_ui(&vp);
    f32 kx = (f32)r[2] / (f32)s_width, ky = (f32)r[3] / (f32)s_height;
    vp.TopLeftX = (f32)r[0] + vp.TopLeftX * kx, vp.Width *= kx;
    vp.TopLeftY = (f32)r[1] + vp.TopLeftY * ky, vp.Height *= ky;
    clip.left = (LONG)(vp.TopLeftX + 0.5f), clip.top = (LONG)(vp.TopLeftY + 0.5f);
    clip.right = (LONG)(vp.TopLeftX + vp.Width + 0.5f), clip.bottom = (LONG)(vp.TopLeftY + vp.Height + 0.5f);
    ID3D11ShaderResourceView_GetResource(view, &res);
    ID3D11Texture2D_GetDesc((ID3D11Texture2D *)res, &td);
    ID3D11Resource_Release(res);
    if (src[0] < src[2] && src[1] < src[3] && src[2] <= td.Width && src[3] <= td.Height) {
        f32 sx = vp.Width / (f32)(src[2] - src[0]), sy = vp.Height / (f32)(src[3] - src[1]);
        vp.TopLeftX -= (f32)src[0] * sx, vp.Width = (f32)td.Width * sx;
        vp.TopLeftY -= (f32)src[1] * sy, vp.Height = (f32)td.Height * sy;
    }
    ID3D11DeviceContext_OMSetRenderTargets(c, 1, &g_gfx.draw_rtv, NULL);
    ID3D11DeviceContext_OMSetBlendState(c, NULL, NULL, 0xFFFFFFFFu);
    ID3D11DeviceContext_OMSetDepthStencilState(c, NULL, 0);
    ID3D11DeviceContext_RSSetState(c, rs);
    ID3D11DeviceContext_RSSetViewports(c, 1, &vp);
    ID3D11DeviceContext_RSSetScissorRects(c, 1, &clip);
    ID3D11DeviceContext_IASetInputLayout(c, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(c, s_bvs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(c, s_bps, NULL, 0);
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &view);
    ID3D11DeviceContext_PSSetSamplers(c, 0, 1, &s_samp[2][2][0]);
    ID3D11DeviceContext_Draw(c, 3, 0);
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, none);
    ID3D11DeviceContext_RSSetState(c, NULL);
}

/* How much wider than the title's projection Hor+ draws full-screen scenes (1 when it does not). A title that culls
 * against its own 4:3 frustum widens that frustum by the same factor, so objects at the extended edges stay drawn. */
float xbp_d3d_scene_widen(void)
{
    float ratio = view_ratio();
    return xbp_display.horplus && ratio > 1 ? ratio : 1;
}

/* For native title code that lays out its own view. Between title_view(1) and title_view(0) the guest viewport is
 * stretched over the whole frame and Hor+ changes neither projection nor UI, so the title has to draw with a
 * projection and a layout of the frame's shape: xbp_d3d_view_ratio() times as wide as the 4:3 ones. */
float xbp_d3d_view_ratio(void) { return xbp_display.horplus ? view_ratio() : 1; }
void xbp_d3d_title_view(int on) { xbp_display.title_view = on; }

/* For a measured run, to check what was really drawn: Direct3D's own viewport, in host pixels. It costs a draw nothing. */
int xbp_d3d_drawn_view(float view[6])
{
    D3D11_VIEWPORT vp = {0};
    UINT n = 1;
    if (!s_ok || !s_bound_rtv || !(s_bound_rtv == s_back.rtv || full_size(g_xd.rt))) return 0;
    gfx_lock();
    ID3D11DeviceContext_RSGetViewports(g_gfx.ctx, &n, &vp);
    gfx_unlock();
    const float is[6] = {vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height, (float)s_width, (float)s_height};
    memcpy(view, is, sizeof is);
    return n == 1;
}
