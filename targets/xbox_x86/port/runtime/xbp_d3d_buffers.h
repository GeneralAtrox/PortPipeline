/* D3D11 allocations and sampler cache, private to xbp_d3d_gpu.c. */
static int make_buffers(void)
{
    D3D11_BUFFER_DESC b;
    D3D11_SHADER_RESOURCE_VIEW_DESC v;
    D3D11_FEATURE_DATA_D3D11_OPTIONS opt;
    memset(&b, 0, sizeof b), memset(&v, 0, sizeof v);
    b.ByteWidth = RING_V * sizeof(XbpHv), b.Usage = D3D11_USAGE_DYNAMIC, b.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    b.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE, b.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, b.StructureByteStride = sizeof(XbpHv);
    if (FAILED(ID3D11Device_CreateBuffer(g_gfx.dev, &b, NULL, &s_vb))) return 0;
    v.Format = DXGI_FORMAT_UNKNOWN, v.ViewDimension = D3D11_SRV_DIMENSION_BUFFER, v.Buffer.NumElements = RING_V;
    if (FAILED(ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)s_vb, &v, &s_vb_srv))) return 0;
    b.ByteWidth = RING_I * 4u, b.BindFlags = D3D11_BIND_INDEX_BUFFER, b.MiscFlags = 0, b.StructureByteStride = 0;
    if (FAILED(ID3D11Device_CreateBuffer(g_gfx.dev, &b, NULL, &s_ib))) return 0;
    b.ByteWidth = sizeof(DrawConstants), b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(ID3D11Device_CreateBuffer(g_gfx.dev, &b, NULL, &s_cb))) return 0;
    memset(&opt, 0, sizeof opt);
    if (SUCCEEDED(ID3D11Device_CheckFeatureSupport(g_gfx.dev, D3D11_FEATURE_D3D11_OPTIONS, &opt, sizeof opt)))
        s_no_overwrite = opt.MapNoOverwriteOnDynamicBufferSRV != 0;
    return 1;
}

static ID3D11SamplerState *sampler(u32 u, u32 v, u32 mip)
{
    static const D3D11_TEXTURE_ADDRESS_MODE modes[] = {
        D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_MIRROR, D3D11_TEXTURE_ADDRESS_CLAMP
    };
    D3D11_SAMPLER_DESC s = {0};
    ID3D11SamplerState **state;
    u = u == 2u ? 1u : (u == 3u || u == 5u) ? 2u : 0u;
    v = v == 2u ? 1u : (v == 3u || v == 5u) ? 2u : 0u;
    /* D3DTSS_MIPFILTER: NONE pins LOD zero, POINT rounds, LINEAR interpolates. */
    if (mip > 2u) mip = 2u;
    state = &s_samp[u][v][mip];
    if (*state) return *state;
    s.Filter = mip == 1u ? D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT : D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    s.MaxLOD = mip ? D3D11_FLOAT32_MAX : 0.0f;
    s.ComparisonFunc = D3D11_COMPARISON_NEVER;
    s.AddressU = modes[u], s.AddressV = modes[v], s.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    ID3D11Device_CreateSamplerState(g_gfx.dev, &s, state);
    return *state;
}

static int supported(DXGI_FORMAT fmt, u32 samples)
{
    UINT levels = 0;
    return SUCCEEDED(ID3D11Device_CheckMultisampleQualityLevels(g_gfx.dev, fmt, samples, &levels)) && levels;
}

static int make_targets(void)
{
    D3D11_TEXTURE2D_DESC t = {0};
    D3D11_DEPTH_STENCIL_VIEW_DESC depth = {0};
    XbpDisplay d = xbp_display;
    s_width = s_w, s_height = s_h, s_samples = 1;
    if (d.render) {
        s_width = d.width ? d.width : d.scale ? d.scale * s_w : g_gfx.frame_w;
        s_height = d.height ? d.height : d.scale ? d.scale * s_h : g_gfx.frame_h;
        if (d.samples > 1 && supported(DXGI_FORMAT_R8G8B8A8_UNORM, d.samples) &&
            supported(DXGI_FORMAT_D24_UNORM_S8_UINT, d.samples)) s_samples = d.samples;
        else if (d.samples > 1) port_log("d3d: %ux MSAA unavailable, using 1x\n", d.samples);
    }
    port_log("d3d: internal %ux%u MSAA %ux, Hor+ %d, native wide %d\n", s_width, s_height, s_samples,
             d.horplus, d.horplus && d.native_wide);
    if (!make_color(&s_back, s_width, s_height, s_samples)) return 0;
    t.Width = s_width, t.Height = s_height, t.MipLevels = 1, t.ArraySize = 1;
    t.SampleDesc.Count = s_samples;
    t.Format = DXGI_FORMAT_R24G8_TYPELESS, t.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    if (s_back.ms) t.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
    depth.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    depth.ViewDimension = s_back.ms ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &t, NULL, &s_ds))) return 0;
    if (FAILED(ID3D11Device_CreateDepthStencilView(g_gfx.dev, (ID3D11Resource *)s_ds, &depth, &s_dsv))) return 0;
    return sampler(3u, 3u, 0u) != NULL;
}
