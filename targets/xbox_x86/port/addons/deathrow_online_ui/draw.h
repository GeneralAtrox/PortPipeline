/* Textured, tinted quads in the 640x480 screen the menus are laid out in, centred in a frame of any shape. Quads go
 * to one constant buffer and the vertex shader picks them by vertex number. Straight alpha. */
enum { DRO_BATCH = 512 };
static const char dro_hlsl[] =
    "cbuffer Q : register(b0) { float4 quad[1536]; };\n"
    "struct P { float4 p : SV_Position; float2 uv : TEXCOORD; float4 c : COLOR; };\n"
    "P vs_main(uint id : SV_VertexID) {\n"
    "  uint q = id / 6, k = id % 6;\n"
    "  float2 corner = float2(k == 1 || k == 2 || k == 4 ? 1 : 0, k == 2 || k == 4 || k == 5 ? 1 : 0);\n"
    "  float4 r = quad[q * 3], u = quad[q * 3 + 1];\n"
    "  P o; o.p = float4(lerp(r.xy, r.zw, corner), 0, 1); o.uv = lerp(u.xy, u.zw, corner);\n"
    "  o.c = quad[q * 3 + 2]; return o; }\n"
    "Texture2D t : register(t0); SamplerState s : register(s0);\n"
    "float4 ps_main(P i) : SV_Target { return t.Sample(s, i.uv) * i.c; }\n";

static struct {
    ID3D11Device *dev;
    ID3D11VertexShader *vs;
    ID3D11PixelShader *ps;
    ID3D11Buffer *cb, *old_cb;
    ID3D11SamplerState *samp, *old_samp;
    ID3D11BlendState *blend;
    ID3D11RasterizerState *raster, *old_raster;
    ID3D11ShaderResourceView *bound;
    u32 count, rect[4];
    f32 quad[DRO_BATCH][3][4];
} dro_gpu;

static void dro_gpu_release(void)
{
    if (dro_gpu.vs) ID3D11VertexShader_Release(dro_gpu.vs);
    if (dro_gpu.ps) ID3D11PixelShader_Release(dro_gpu.ps);
    if (dro_gpu.cb) ID3D11Buffer_Release(dro_gpu.cb);
    if (dro_gpu.samp) ID3D11SamplerState_Release(dro_gpu.samp);
    if (dro_gpu.blend) ID3D11BlendState_Release(dro_gpu.blend);
    if (dro_gpu.raster) ID3D11RasterizerState_Release(dro_gpu.raster);
    memset(&dro_gpu, 0, sizeof dro_gpu);
    dro_release_views();
}

static int dro_gpu_ready(void)
{
    if (dro_gpu.dev != g_gfx.dev) {
        dro_gpu_release(); /* a new device: everything on the old one goes */
        dro_gpu.dev = g_gfx.dev;
        D3D11_BUFFER_DESC bd = {0};
        bd.ByteWidth = sizeof dro_gpu.quad;
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        D3D11_SAMPLER_DESC sd = {0};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        D3D11_BLEND_DESC blend = {0};
        D3D11_RENDER_TARGET_BLEND_DESC *rt = &blend.RenderTarget[0];
        rt->BlendEnable = TRUE;
        rt->SrcBlend = D3D11_BLEND_SRC_ALPHA;
        rt->DestBlend = rt->DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        rt->SrcBlendAlpha = D3D11_BLEND_ONE;
        rt->BlendOp = rt->BlendOpAlpha = D3D11_BLEND_OP_ADD;
        rt->RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        D3D11_RASTERIZER_DESC rd = {0};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = TRUE;
        if (!gfx_shaders(dro_hlsl, "Deathrow online", &dro_gpu.vs, &dro_gpu.ps)) return 0;
        ID3D11Device_CreateBuffer(g_gfx.dev, &bd, NULL, &dro_gpu.cb);
        ID3D11Device_CreateSamplerState(g_gfx.dev, &sd, &dro_gpu.samp);
        ID3D11Device_CreateBlendState(g_gfx.dev, &blend, &dro_gpu.blend);
        ID3D11Device_CreateRasterizerState(g_gfx.dev, &rd, &dro_gpu.raster);
    }
    return dro_gpu.vs && dro_gpu.ps && dro_gpu.cb && dro_gpu.samp && dro_gpu.blend && dro_gpu.raster;
}

/* Over the resolved frame. The renderer sets its own pipeline again afterwards; what it may keep is put back. */
static void dro_begin(void)
{
    ID3D11DeviceContext *c = g_gfx.ctx;
    D3D11_VIEWPORT vp = {0};
    vp.Width = (f32)g_gfx.frame_w, vp.Height = (f32)g_gfx.frame_h, vp.MaxDepth = 1;
    gfx_screen_rect(g_gfx.frame_w, g_gfx.frame_h, g_gfx.wide_k, g_gfx.tall_k, dro_gpu.rect);
    ID3D11DeviceContext_VSGetConstantBuffers(c, 0, 1, &dro_gpu.old_cb);
    ID3D11DeviceContext_PSGetSamplers(c, 0, 1, &dro_gpu.old_samp);
    ID3D11DeviceContext_RSGetState(c, &dro_gpu.old_raster);
    ID3D11DeviceContext_OMSetRenderTargets(c, 1, &g_gfx.frame_rtv, NULL);
    ID3D11DeviceContext_OMSetBlendState(c, dro_gpu.blend, NULL, 0xFFFFFFFFu);
    ID3D11DeviceContext_OMSetDepthStencilState(c, NULL, 0);
    ID3D11DeviceContext_RSSetState(c, dro_gpu.raster);
    ID3D11DeviceContext_RSSetViewports(c, 1, &vp);
    ID3D11DeviceContext_IASetInputLayout(c, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(c, dro_gpu.vs, NULL, 0);
    ID3D11DeviceContext_GSSetShader(c, NULL, NULL, 0);
    ID3D11DeviceContext_PSSetShader(c, dro_gpu.ps, NULL, 0);
    ID3D11DeviceContext_VSSetConstantBuffers(c, 0, 1, &dro_gpu.cb);
    ID3D11DeviceContext_PSSetSamplers(c, 0, 1, &dro_gpu.samp);
    dro_gpu.bound = NULL;
    dro_gpu.count = 0;
}

static void dro_flush(void)
{
    ID3D11DeviceContext *c = g_gfx.ctx;
    D3D11_MAPPED_SUBRESOURCE map;
    if (dro_gpu.count &&
        SUCCEEDED(ID3D11DeviceContext_Map(c, (ID3D11Resource *)dro_gpu.cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &map))) {
        memcpy(map.pData, dro_gpu.quad, dro_gpu.count * sizeof dro_gpu.quad[0]);
        ID3D11DeviceContext_Unmap(c, (ID3D11Resource *)dro_gpu.cb, 0);
        ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &dro_gpu.bound);
        ID3D11DeviceContext_Draw(c, dro_gpu.count * 6, 0);
    }
    dro_gpu.count = 0;
}

static void dro_end(void)
{
    ID3D11DeviceContext *c = g_gfx.ctx;
    ID3D11ShaderResourceView *none = NULL;
    dro_flush();
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &none);
    ID3D11DeviceContext_OMSetRenderTargets(c, 0, NULL, NULL);
    ID3D11DeviceContext_VSSetConstantBuffers(c, 0, 1, &dro_gpu.old_cb);
    ID3D11DeviceContext_PSSetSamplers(c, 0, 1, &dro_gpu.old_samp);
    ID3D11DeviceContext_RSSetState(c, dro_gpu.old_raster);
    if (dro_gpu.old_cb) ID3D11Buffer_Release(dro_gpu.old_cb);
    if (dro_gpu.old_samp) ID3D11SamplerState_Release(dro_gpu.old_samp);
    if (dro_gpu.old_raster) ID3D11RasterizerState_Release(dro_gpu.old_raster);
    dro_gpu.old_cb = NULL, dro_gpu.old_samp = NULL, dro_gpu.old_raster = NULL;
}

/* Corners in frame pixels; colour 0xAARRGGBB. */
static void dro_quad_px(int id, const f32 p[4], const f32 uv[4], u32 argb)
{
    ID3D11ShaderResourceView *srv = dro_view(id);
    if (!srv) return;
    if (srv != dro_gpu.bound || dro_gpu.count == DRO_BATCH) {
        dro_flush();
        dro_gpu.bound = srv;
    }
    f32 (*q)[4] = dro_gpu.quad[dro_gpu.count++];
    f32 fw = (f32)g_gfx.frame_w, fh = (f32)g_gfx.frame_h;
    q[0][0] = p[0] / fw * 2 - 1, q[0][1] = 1 - p[1] / fh * 2;
    q[0][2] = p[2] / fw * 2 - 1, q[0][3] = 1 - p[3] / fh * 2;
    memcpy(q[1], uv, sizeof q[1]);
    q[2][0] = (f32)(argb >> 16 & 255u) / 255, q[2][1] = (f32)(argb >> 8 & 255u) / 255;
    q[2][2] = (f32)(argb & 255u) / 255, q[2][3] = (f32)(argb >> 24) / 255;
}

/* A rectangle of a disc texture (texels) at a rectangle of the 640x480 screen. */
static void dro_cut(int id, f32 sx, f32 sy, f32 sw, f32 sh, f32 x, f32 y, f32 w, f32 h, u32 argb)
{
    f32 kx = (f32)dro_gpu.rect[2] / 640, ky = (f32)dro_gpu.rect[3] / 480;
    f32 tw = (f32)dro_tex[id].w, th = (f32)dro_tex[id].h;
    f32 p[4], uv[4];
    if (!dro_tex[id].w) return;
    p[0] = (f32)dro_gpu.rect[0] + x * kx, p[1] = (f32)dro_gpu.rect[1] + y * ky;
    p[2] = p[0] + w * kx, p[3] = p[1] + h * ky;
    uv[0] = sx / tw, uv[1] = sy / th, uv[2] = (sx + sw) / tw, uv[3] = (sy + sh) / th;
    dro_quad_px(id, p, uv, argb);
}
