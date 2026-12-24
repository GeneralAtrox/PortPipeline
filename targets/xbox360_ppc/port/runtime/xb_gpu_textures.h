/* A guest texture's host object, its time kept for the slow-frame records (play_hitch.h) */
static HRESULT make_texture(const D3D11_TEXTURE2D_DESC *d, ID3D11Texture2D **out)
{
    u64 began = hitch_begin();
    HRESULT hr = ID3D11Device_CreateTexture2D(s_dev, d, 0, out);
    hitch_end(HT_TEX_UPLOAD, began);
    return hr;
}

/* Allocations and viewports for a resolved texture must agree on the last pixel. */
static unsigned scaled_texels(float extent, float scale)
{
    unsigned n = (unsigned)(extent * scale + 0.5f);
    return n ? n : 1;
}

/* A one-pixel resolve is a scalar. Scaling it would run the reduction at
 * several different UVs and give the guest just one off-centre sample. */
static unsigned square_texels(float extent)
{
    return extent == 1 ? 1 : scaled_texels(extent, s_scale_y);
}

/* A host texture for a guest header the game made: full-screen sized ones follow the output's scale. A header that now describes another
 * size gets a new host texture: Too Human makes a 650x650 render target at 200aec90 at start-up, and later its movie and quote card frames
 * are resolved into a 1280x720 texture header at the same address, which Swap shows. Kept at 650x650, the frame was cut to its top-left
 * corner and stretched over the window */
XbHostTex *xb_gpu_tex(u64 key, unsigned w, unsigned h, int format, int target, int depth)
{
    u32 guest = (u32)key;
    XbHostTex *t;
    D3D11_TEXTURE2D_DESC d;
    HRESULT hr;
    unsigned gw = w, gh = h;
    gpu_init();
    t = (XbHostTex *)xb_host_object(key, sizeof *t);
    if (target == 2 || depth) {   /* a surface (target 2, or depth): what the GPU draws into, on the console memory no draw samples, so only its size
                                   * as a limit matters, and the host makes it at least the frame's size. Too Human's scene surface 400febc0 reads as
                                   * 640x736 and the game draws a 1280x720 viewport into it; made at its own size it held a quarter of the scene, and a
                                   * depth surface must match its colour surface's size on the host. Textures (resolve destinations) keep their size */
        if (w < s_game_w) w = s_game_w;
        if (h < s_game_h) h = s_game_h;
    }
    if (w == s_game_w) {   /* a full-width surface follows the output scale. The game draws its frame in two tiles, 821d00a8 BeginTiling to 821d0708 EndTiling, on a target of one tile's
                            * height (1280x384, first made by 82093cf0): the host has no tiles and the target is the whole frame */
        if (h < s_game_h) h = s_game_h;
        h = (unsigned)(h * s_scale_y + 0.5f);
        w = s_tgt_w;
    } else if (w == h) {
        w = h = square_texels((float)w);
    } else {   /* every other target follows the same scale: bind_targets scales every viewport, and Too Human's post passes draw into 320x180 and
                * 162x162 targets with viewports their own size. Kept at the game's size, the picture came out in their top-left quarter (MAGNUS
                * headless at scale 0.5, 2026-11-06) */
        w = scaled_texels((float)w, s_scale);
        h = scaled_texels((float)h, s_scale_y);
    }
    if (t->tex) {   /* up to four shapes a header keeps a host texture each: Too Human's 200aec90 is a 650x650 target and the 1280x720 frame Swap shows in turn,
                     * every frame, and making one again emptied the frame it held (2026-11-06: every saved menu frame black) */
        XbHostTex *a;
        unsigned n = 0;
        for (a = t; a; a = a->alt, n++)
            if (a->tex && a->w == w && a->h == h && a->format == format && a->depth == depth && (depth || !target || a->rtv)) return a;
        if (t->remade++ < 8) port_log("d3d header %08x is now %ux%u%s: %s (%ux%u)\n", guest, gw, gh, depth ? ", depth" : "", n < 4 ? "a host texture beside its first" : "its host texture is made again", t->w, t->h);
        if (n < 4) {
            a = (XbHostTex *)calloc(1, sizeof *a);
            if (!a) xb_stop("d3d_host", "no memory for another host texture", guest);
            a->alt = t->alt, t->alt = a, t = a;
        } else {
            if (t->srv) ID3D11ShaderResourceView_Release(t->srv);
            if (t->rtv) ID3D11RenderTargetView_Release(t->rtv);
            if (t->dsv) ID3D11DepthStencilView_Release(t->dsv);
            ID3D11Texture2D_Release(t->tex);
            t->tex = 0, t->srv = 0, t->rtv = 0, t->dsv = 0;
        }
    }
    t->format = format, t->depth = depth;
    memset(&d, 0, sizeof d);
    d.Width = t->w = w;
    d.Height = t->h = h;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = depth ? DXGI_FORMAT_R24G8_TYPELESS : (DXGI_FORMAT)format;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = (depth ? D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE : D3D11_BIND_SHADER_RESOURCE) | (target ? D3D11_BIND_RENDER_TARGET : 0);
    hr = make_texture(&d, &t->tex);
    if (FAILED(hr)) gpu_fail("CreateTexture2D", hr);
    if (depth) {
        D3D11_DEPTH_STENCIL_VIEW_DESC dv;
        memset(&dv, 0, sizeof dv);
        dv.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        ID3D11Device_CreateDepthStencilView(s_dev, (ID3D11Resource *)t->tex, &dv, &t->dsv);
        depth_srv(t);
    } else {
        ID3D11Device_CreateShaderResourceView(s_dev, (ID3D11Resource *)t->tex, 0, &t->srv);
        if (target) ID3D11Device_CreateRenderTargetView(s_dev, (ID3D11Resource *)t->tex, 0, &t->rtv);
    }
    return t;
}

/* A host texture at the size the game made it, filled from memory with xb_gpu_upload: art, which does not follow the output's scale. */
XbHostTex *xb_gpu_tex_plain(u64 key, unsigned w, unsigned h)
{
    XbHostTex *t;
    D3D11_TEXTURE2D_DESC d;
    HRESULT hr;
    gpu_init();
    t = (XbHostTex *)xb_host_object(key, sizeof *t);
    if (t->tex) return t;
    memset(&d, 0, sizeof d);
    d.Width = t->w = w;
    d.Height = t->h = h;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = key & XB_FETCH_SIGNED ? DXGI_FORMAT_R32G32B32A32_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    hr = make_texture(&d, &t->tex);
    if (FAILED(hr)) gpu_fail("CreateTexture2D", hr);
    ID3D11Device_CreateShaderResourceView(s_dev, (ID3D11Resource *)t->tex, 0, &t->srv);
    return t;
}

XbHostTex *xb_gpu_tex_cube(u64 key, unsigned size)
{
    XbHostTex *t;
    D3D11_TEXTURE2D_DESC d;
    D3D11_SHADER_RESOURCE_VIEW_DESC v;
    HRESULT hr;
    gpu_init();
    t = (XbHostTex *)xb_host_object(key, sizeof *t);
    if (t->tex) return t;
    memset(&d, 0, sizeof d);
    d.Width = d.Height = t->w = t->h = size;
    d.MipLevels = 1;
    d.ArraySize = 6;
    d.Format = key & XB_FETCH_SIGNED ? DXGI_FORMAT_R32G32B32A32_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    d.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
    hr = make_texture(&d, &t->tex);
    if (FAILED(hr)) gpu_fail("CreateTexture2D (cube)", hr);
    memset(&v, 0, sizeof v);
    v.Format = d.Format;
    v.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
    v.TextureCube.MipLevels = 1;
    ID3D11Device_CreateShaderResourceView(s_dev, (ID3D11Resource *)t->tex, &v, &t->srv);
    t->cube = 1;
    return t;
}

void xb_gpu_upload_face(XbHostTex *t, unsigned face, const void *rgba, unsigned pitch)
{
    ID3D11DeviceContext_UpdateSubresource(s_ctx, (ID3D11Resource *)t->tex, face, 0, rgba, pitch, 0);   /* one level: subresource = face */
}

/* A depth texture's shader view, its 24 depth bits as a 0..1 value: what a resolve of the depth surface copies (XB_DEPTH_RESOLVE) */
static void depth_srv(XbHostTex *t)
{
    D3D11_SHADER_RESOURCE_VIEW_DESC sv;
    if (!xb_depth_resolve_on()) return;   /* off: depth textures stay without a view, as before */
    memset(&sv, 0, sizeof sv);
    sv.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sv.Texture2D.MipLevels = 1;
    if (FAILED(ID3D11Device_CreateShaderResourceView(s_dev, (ID3D11Resource *)t->tex, &sv, &t->srv))) t->srv = 0;
}

/* XB_DEPTH_RESOLVE (on by default since 2026-12-08; =0 turns it off. Its white title of 2026-11-15 was not the copy: the copy holds the console's
 * reversed depth (InvDeviceZToWorldZ gives 2,200-8,300 units on the title), and the light function it unlocks drew unblended, see blend_for_draw's
 * alpha_factor; see xb_d3d_draw.h's Resolve and DESIGN_RESOLVE.md): a Resolve of the depth surface copies the host's depth into the destination's
 * host texture, the depth in every channel, as the console's resolve puts the depth surface in memory for a k_24_8_FLOAT fetch. Off, that
 * resolve is skipped as before and the texture sampled there keeps whatever the host held for its memory */
int xb_depth_resolve_on(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_DEPTH_RESOLVE"); on = !(e && e[0] == '0'); }
    return on && xb_depth_on();
}

/* The depth texture the draws use now (at render target 0's size), or 0 */
XbHostTex *xb_gpu_depth_now(void)
{
    gpu_init();
    return xb_depth_on() ? depth_tex() : (s_depth && s_depth->dsv ? s_depth : 0);
}

/* XB_DEPTH_RESOLVE: what a Resolve of the depth surface copies. The bound depth surface keeps a host texture per colour target's size (depth_tex);
 * the one its depth-writing draws used last holds the scene. xb_gpu_depth_now gave the one of the target bound at the resolve: Too Human's scene
 * draws its depth on surface 28 at 1280x736 and resolves with a 1280x720 target bound, so the copy read a cleared texture (2026-11-15 log,
 * "the host's depth 1280x720 copied") */
XbHostTex *xb_gpu_depth_scene(void)
{
    XbHostTex *a, *best;
    gpu_init();
    if (!xb_depth_on() || !s_depth || !s_depth->dsv) return 0;
    best = s_depth;
    for (a = s_depth->alt; a; a = a->alt)
        if (a->depth && a->dsv && a->zstamp > best->zstamp) best = a;
    return best;
}
int xb_gpu_depth_zconv(const XbHostTex *t) { return t ? t->zconv : 0; }
