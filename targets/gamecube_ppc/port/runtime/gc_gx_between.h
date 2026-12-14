/* A second presentation sample for add-ons that interpolate a 30 Hz scene.
 * Private to gc_gx_display.c. Start by cloning the current display pass,
 * then replay each subsequent batch with only its host vertices changed.
 * EFB copies, readback, the guest clock and the XFB counter are untouched. */
static u32 between_owner;
static GxBetweenFn interpolate;
static int requested, collecting, moved, showing, filtered;
static ID3D11Texture2D *between_color;
static ID3D11RenderTargetView *between_logic;
static DisplayCopy between_copies[_countof(copies)];
static u64 between_mask;
static ID3D11ShaderResourceView *between_srv;
ID3D11RenderTargetView *gx_between_rt;
ID3D11DepthStencilView *gx_between_depth;

static void between_release(void)
{
    collecting = requested = moved = showing = 0;
    for (u32 i = 0; i < _countof(between_copies); ++i) drop_copy(between_copies + i);
    DROP(ID3D11RenderTargetView, between_logic);
    DROP(ID3D11RenderTargetView, gx_between_rt);
    DROP(ID3D11DepthStencilView, gx_between_depth);
    DROP(ID3D11ShaderResourceView, between_srv);
    DROP(ID3D11Texture2D, between_color);
}

int gx_between_add(u32 owner, GxBetweenFn fn)
{
    if (!owner || !fn || between_owner) return 0;
    between_owner = owner;
    interpolate = fn;
    return 1;
}

void gx_between_request(u32 owner, int enabled)
{
    if (owner && owner == between_owner) requested = enabled;
}

static void between_remove(u32 owner)
{
    if (!owner || owner != between_owner) return;
    between_owner = 0;
    interpolate = NULL;
    between_release();
}

static int between_create(void)
{
    D3D11_TEXTURE2D_DESC d;
    D3D11_RENDER_TARGET_VIEW_DESC v;
    D3D11_SHADER_RESOURCE_VIEW_DESC s;
    ID3D11Texture2D *z = NULL;
    ID3D11Device *dev = g_gfx.dev;
    ID3D11Texture2D_GetDesc(color, &d);
    ID3D11RenderTargetView_GetDesc(gx_display_rt, &v);
    ID3D11ShaderResourceView_GetDesc(srv, &s);
    if (FAILED(ID3D11Device_CreateTexture2D(dev, &d, NULL, &between_color)) ||
        FAILED(ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)between_color, &v, &gx_between_rt))) return 0;
    v.Format = DXGI_FORMAT_R8G8B8A8_UINT;
    if (logic && FAILED(ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)between_color, &v, &between_logic))) return 0;
    if (!resolve && FAILED(ID3D11Device_CreateShaderResourceView(dev, (ID3D11Resource *)between_color, &s, &between_srv)))
        return 0;
    d.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    d.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    if (FAILED(ID3D11Device_CreateTexture2D(dev, &d, NULL, &z))) return 0;
    HRESULT hr = ID3D11Device_CreateDepthStencilView(dev, (ID3D11Resource *)z, NULL, &gx_between_depth);
    ID3D11Texture2D_Release(z);
    return SUCCEEDED(hr);
}

static void between_begin(void)
{
    if (!requested || collecting || !gx_display_rt) return;
    gx_submit_flush();
    if (!between_color && !between_create()) { between_release(); return; }
    ID3D11Resource *src, *dst;
    ID3D11DepthStencilView_GetResource(gx_display_depth, &src);
    ID3D11DepthStencilView_GetResource(gx_between_depth, &dst);
    ID3D11DeviceContext_CopyResource(g_gfx.ctx, dst, src);
    ID3D11Resource_Release(src);
    ID3D11Resource_Release(dst);
    ID3D11DeviceContext_CopyResource(g_gfx.ctx, (ID3D11Resource *)between_color, (ID3D11Resource *)color);
    between_mask = 0;
    collecting = 1;
}

int gx_between_active(void) { return collecting; }
int gx_between_show(int on)
{
    showing = on && collecting && moved && requested && !filtered;
    return showing;
}

static void between_draw(const GxVtx *vertices, u32 n, int bitwise)
{
    static GxVtx copy[GX_BATCH_VERTICES];
    const GxVtx *source = vertices;
    if (n <= GX_BATCH_VERTICES) {
        memcpy(copy, vertices, n * sizeof *copy);
        moved |= interpolate(copy, n);
        source = copy;
    }
    GxVtx *dst = gx_submit_map(n);
    if (!dst) return;
    memcpy(dst, source, n * sizeof *dst);
    gx_submit_unmap();
    /* A shadow mask can be assembled with logic ops between two copies.
     * Sample this field's own colour and mask, including the restore pass.
     * Earlier fields and copies made before the fork still use the original. */
    if (substituted && between_mask) {
        ID3D11ShaderResourceView *views[8];
        memcpy(views, mirrored, sizeof views);
        for (u32 i = 0; i < 8; ++i) if (views[i] != native[i]) {
            for (u32 j = 0; j < _countof(copies); ++j)
                if ((between_mask & (1ull << j)) && views[i] == copies[j].view && between_copies[j].view) {
                    views[i] = between_copies[j].view;
                    break;
                }
        }
        ID3D11DeviceContext_PSSetShaderResources(g_gfx.ctx, 0, 8, views);
    }
    ID3D11DeviceContext_OMSetRenderTargets(g_gfx.ctx, 1, bitwise ? &between_logic : &gx_between_rt, gx_between_depth);
    gx_submit_draw(n);
}
