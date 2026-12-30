/* One immediate context. A blit, present, stream-output check or restore ends the run of known binds.
 * Keep the full two bias words: truncating them into the packed raster flags would alias distinct states. */
typedef struct RasterKey { u32 flags, bias, slope; } RasterKey;
static struct {
    ID3D11BlendState *blend;
    ID3D11DepthStencilState *depth;
    ID3D11RasterizerState *raster;
    ID3D11PixelShader *ps;
    float factor[4];
    u32 ref;
    int topo;
    RasterKey key;
    D3D11_VIEWPORT vp;
} s_dirty;

static void xbp_d3d_dirty_reset(void)
{
    s_draw_pipeline_bound = 0;
    s_bound_rtv = NULL;
    s_bound_dsv = NULL;
    memset(s_bound_srv, 0, sizeof s_bound_srv);
    memset(s_bound_samp, 0, sizeof s_bound_samp);
    memset(&s_dirty, 0, sizeof s_dirty);
}

static ID3D11RasterizerState *raster_state(int topo, u32 cull, u32 wire)
{
    static D3D11_RASTERIZER_DESC keys[NCACHE];
    static u32 replace;
    D3D11_RASTERIZER_DESC d = {0};
    d.FillMode = wire ? D3D11_FILL_WIREFRAME : D3D11_FILL_SOLID, d.DepthClipEnable = TRUE;
    d.MultisampleEnable = s_samples > 1, d.ScissorEnable = g_xd.scissor_count != 0;
    d.CullMode = cull == 1u ? D3D11_CULL_FRONT : cull == 2u ? D3D11_CULL_BACK : D3D11_CULL_NONE;
    if (topo == XG_TRIS && g_xd.simple[wire ? 0xD : 0xE]) {
        float units;
        memcpy(&units, &g_xd.simple[0x22], sizeof units);
        memcpy(&d.SlopeScaledDepthBias, &g_xd.simple[0x21], sizeof units);
        d.DepthBias = (INT)fmaxf(-16777215, fminf(16777215, units));
    }
    u32 i;
    for (i = 0; i < NCACHE && s_rs[i]; ++i)
        if (!memcmp(&d, &keys[i], sizeof d)) return s_rs[i];
    if (i == NCACHE) {
        i = replace++ % NCACHE;
        ID3D11RasterizerState_Release(s_rs[i]);
        s_rs[i] = NULL;
    }
    keys[i] = d;
    ID3D11Device_CreateRasterizerState(g_gfx.dev, &d, &s_rs[i]);
    return s_rs[i];
}

static void bind_draw_state(ID3D11DeviceContext *c, int topo, const D3D11_VIEWPORT *vp, ID3D11PixelShader *ps)
{
    static const D3D11_PRIMITIVE_TOPOLOGY tp[] = {D3D11_PRIMITIVE_TOPOLOGY_POINTLIST, D3D11_PRIMITIVE_TOPOLOGY_LINELIST,
                                                  D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST};
    int force = !s_draw_pipeline_bound;
    ID3D11BlendState *blend = blend_state();
    ID3D11DepthStencilState *depth = depth_state();
    u32 ref = g_xd.simple[0x1A] & 255u;
    u32 cull = g_xd.cull == 0x900u ? 1u : g_xd.cull == 0x901u ? 2u : 0, wire = g_xd.fill == 0x1B01u;
    if (topo != XG_TRIS) cull = wire = 0;
    RasterKey key = {cull | wire << 2 | (g_xd.scissor_count ? 8u : 0) | (s_samples > 1 ? 16u : 0), 0, 0};
    if (topo == XG_TRIS && g_xd.simple[wire ? 0xD : 0xE])
        key.flags |= 32u, key.bias = g_xd.simple[0x22], key.slope = g_xd.simple[0x21];
    float factor[4];
    blend_factor(factor);
    if (force || blend != s_dirty.blend || memcmp(factor, s_dirty.factor, sizeof factor)) {
        ID3D11DeviceContext_OMSetBlendState(c, blend, factor, ~0u);
        s_dirty.blend = blend;
        memcpy(s_dirty.factor, factor, sizeof factor);
    }
    if (force || depth != s_dirty.depth || ref != s_dirty.ref) {
        ID3D11DeviceContext_OMSetDepthStencilState(c, depth, ref);
        s_dirty.depth = depth, s_dirty.ref = ref;
    }
    if (force || !s_dirty.raster || memcmp(&key, &s_dirty.key, sizeof key)) {
        s_dirty.raster = raster_state(topo, cull, wire);
        ID3D11DeviceContext_RSSetState(c, s_dirty.raster);
        s_dirty.key = key;
    }
    if (force || memcmp(vp, &s_dirty.vp, sizeof *vp)) {
        ID3D11DeviceContext_RSSetViewports(c, 1, vp);
        s_dirty.vp = *vp;
    }
    if (force || topo != s_dirty.topo) {
        ID3D11DeviceContext_IASetPrimitiveTopology(c, tp[topo]);
        s_dirty.topo = topo;
    }
    if (force || ps != s_dirty.ps) {
        ID3D11DeviceContext_PSSetShader(c, ps, NULL, 0);
        s_dirty.ps = ps;
    }
}
