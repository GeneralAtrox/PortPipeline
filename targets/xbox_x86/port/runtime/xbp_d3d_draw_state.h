/* D3D11 b0 layout and common draw state, shared by CPU and GPU vertex uploads. */
typedef struct DrawConstants {
    u32 misc[4];
    f32 tf[4], fog_color[4], fog_params[4], blend_alpha[4];
    u32 stages[4][8];
    u32 ps_words[XBP_PS_DEF_WORDS], bump[4][4];
    f32 ps_scale[4][4], points[4];
} DrawConstants;
static DrawConstants s_constants;
static int s_constants_valid;
static ID3D11RenderTargetView *s_bound_rtv;
static ID3D11DepthStencilView *s_bound_dsv;
static ID3D11ShaderResourceView *s_bound_srv[8];
static ID3D11SamplerState *s_bound_samp[4]; /* known only while s_draw_pipeline_bound */
static int s_draw_pipeline_bound;

static void *map(ID3D11Buffer *b, u32 *pos, u32 n, u32 cap)
{
    D3D11_MAPPED_SUBRESOURCE m;
    D3D11_MAP how = D3D11_MAP_WRITE_NO_OVERWRITE;
    if (*pos + n > cap || !s_no_overwrite) *pos = 0, how = D3D11_MAP_WRITE_DISCARD;
    if (*pos == 0) how = D3D11_MAP_WRITE_DISCARD;
    u64 xt = xl_begin();
    HRESULT hr = ID3D11DeviceContext_Map(g_gfx.ctx, (ID3D11Resource *)b, 0, how, 0, &m);
    xl_end(XL_BUFFER, xt);
    if (FAILED(hr)) return NULL;
    return m.pData;
}
