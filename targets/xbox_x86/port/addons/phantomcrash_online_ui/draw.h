/* Textured, tinted quads in the 640x480 screen the menus are laid out in, centred in a frame of any shape. Quads go
 * to one constant buffer and the vertex shader picks them by vertex number. Straight alpha. */
enum { PCO_BATCH = 512 };
static const char pco_hlsl[] =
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
    f32 quad[PCO_BATCH][3][4];
} pco_gpu;

static void pco_gpu_release(void)
{
    if (pco_gpu.vs) ID3D11VertexShader_Release(pco_gpu.vs);
    if (pco_gpu.ps) ID3D11PixelShader_Release(pco_gpu.ps);
    if (pco_gpu.cb) ID3D11Buffer_Release(pco_gpu.cb);
    if (pco_gpu.samp) ID3D11SamplerState_Release(pco_gpu.samp);
    if (pco_gpu.blend) ID3D11BlendState_Release(pco_gpu.blend);
    if (pco_gpu.raster) ID3D11RasterizerState_Release(pco_gpu.raster);
    memset(&pco_gpu, 0, sizeof pco_gpu);
    pco_release_views();
}

static int pco_gpu_ready(void)
{
    if (pco_gpu.dev != g_gfx.dev) {
        pco_gpu_release(); /* a new device: everything on the old one goes */
        pco_gpu.dev = g_gfx.dev;
        D3D11_BUFFER_DESC bd = {0};
        bd.ByteWidth = sizeof pco_gpu.quad;
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        D3D11_SAMPLER_DESC sd = {0};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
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
        if (!gfx_shaders(pco_hlsl, "phantom crash online", &pco_gpu.vs, &pco_gpu.ps)) return 0;
        ID3D11Device_CreateBuffer(g_gfx.dev, &bd, NULL, &pco_gpu.cb);
        ID3D11Device_CreateSamplerState(g_gfx.dev, &sd, &pco_gpu.samp);
        ID3D11Device_CreateBlendState(g_gfx.dev, &blend, &pco_gpu.blend);
        ID3D11Device_CreateRasterizerState(g_gfx.dev, &rd, &pco_gpu.raster);
    }
    return pco_gpu.vs && pco_gpu.ps && pco_gpu.cb && pco_gpu.samp && pco_gpu.blend && pco_gpu.raster;
}

/* Over the resolved frame. The renderer sets its own pipeline again afterwards; what it may keep is put back. */
static void pco_begin(void)
{
    ID3D11DeviceContext *c = g_gfx.ctx;
    D3D11_VIEWPORT vp = {0};
    vp.Width = (f32)g_gfx.frame_w, vp.Height = (f32)g_gfx.frame_h, vp.MaxDepth = 1;
    gfx_screen_rect(g_gfx.frame_w, g_gfx.frame_h, g_gfx.wide_k, g_gfx.tall_k, pco_gpu.rect);
    ID3D11DeviceContext_VSGetConstantBuffers(c, 0, 1, &pco_gpu.old_cb);
    ID3D11DeviceContext_PSGetSamplers(c, 0, 1, &pco_gpu.old_samp);
    ID3D11DeviceContext_RSGetState(c, &pco_gpu.old_raster);
    ID3D11DeviceContext_OMSetRenderTargets(c, 1, &g_gfx.frame_rtv, NULL);
    ID3D11DeviceContext_OMSetBlendState(c, pco_gpu.blend, NULL, 0xFFFFFFFFu);
    ID3D11DeviceContext_OMSetDepthStencilState(c, NULL, 0);
    ID3D11DeviceContext_RSSetState(c, pco_gpu.raster);
    ID3D11DeviceContext_RSSetViewports(c, 1, &vp);
    ID3D11DeviceContext_IASetInputLayout(c, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(c, pco_gpu.vs, NULL, 0);
    ID3D11DeviceContext_GSSetShader(c, NULL, NULL, 0);
    ID3D11DeviceContext_PSSetShader(c, pco_gpu.ps, NULL, 0);
    ID3D11DeviceContext_VSSetConstantBuffers(c, 0, 1, &pco_gpu.cb);
    ID3D11DeviceContext_PSSetSamplers(c, 0, 1, &pco_gpu.samp);
    pco_gpu.bound = NULL;
    pco_gpu.count = 0;
}

static void pco_flush(void)
{
    ID3D11DeviceContext *c = g_gfx.ctx;
    D3D11_MAPPED_SUBRESOURCE map;
    if (pco_gpu.count &&
        SUCCEEDED(ID3D11DeviceContext_Map(c, (ID3D11Resource *)pco_gpu.cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &map))) {
        memcpy(map.pData, pco_gpu.quad, pco_gpu.count * sizeof pco_gpu.quad[0]);
        ID3D11DeviceContext_Unmap(c, (ID3D11Resource *)pco_gpu.cb, 0);
        ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &pco_gpu.bound);
        ID3D11DeviceContext_Draw(c, pco_gpu.count * 6, 0);
    }
    pco_gpu.count = 0;
}

static void pco_end(void)
{
    ID3D11DeviceContext *c = g_gfx.ctx;
    ID3D11ShaderResourceView *none = NULL;
    pco_flush();
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &none);
    ID3D11DeviceContext_OMSetRenderTargets(c, 0, NULL, NULL);
    ID3D11DeviceContext_VSSetConstantBuffers(c, 0, 1, &pco_gpu.old_cb);
    ID3D11DeviceContext_PSSetSamplers(c, 0, 1, &pco_gpu.old_samp);
    ID3D11DeviceContext_RSSetState(c, pco_gpu.old_raster);
    if (pco_gpu.old_cb) ID3D11Buffer_Release(pco_gpu.old_cb);
    if (pco_gpu.old_samp) ID3D11SamplerState_Release(pco_gpu.old_samp);
    if (pco_gpu.old_raster) ID3D11RasterizerState_Release(pco_gpu.old_raster);
    pco_gpu.old_cb = NULL, pco_gpu.old_samp = NULL, pco_gpu.old_raster = NULL;
}

/* Corners in frame pixels; colour 0xAARRGGBB. */
static void pco_quad_px(int id, const f32 p[4], const f32 uv[4], u32 argb)
{
    ID3D11ShaderResourceView *srv = pco_view(id);
    if (!srv) return;
    if (srv != pco_gpu.bound || pco_gpu.count == PCO_BATCH) {
        pco_flush();
        pco_gpu.bound = srv;
    }
    f32 (*q)[4] = pco_gpu.quad[pco_gpu.count++];
    f32 fw = (f32)g_gfx.frame_w, fh = (f32)g_gfx.frame_h;
    q[0][0] = p[0] / fw * 2 - 1, q[0][1] = 1 - p[1] / fh * 2;
    q[0][2] = p[2] / fw * 2 - 1, q[0][3] = 1 - p[3] / fh * 2;
    memcpy(q[1], uv, sizeof q[1]);
    q[2][0] = (f32)(argb >> 16 & 255u) / 255, q[2][1] = (f32)(argb >> 8 & 255u) / 255;
    q[2][2] = (f32)(argb & 255u) / 255, q[2][3] = (f32)(argb >> 24) / 255;
}

/* A rectangle of a disc texture (texels) at a rectangle of the 640x480 screen. */
static void pco_cut(int id, f32 sx, f32 sy, f32 sw, f32 sh, f32 x, f32 y, f32 w, f32 h, u32 argb)
{
    f32 kx = (f32)pco_gpu.rect[2] / 640, ky = (f32)pco_gpu.rect[3] / 480;
    f32 tw = (f32)pco_tex[id].w, th = (f32)pco_tex[id].h;
    f32 p[4], uv[4];
    if (!pco_tex[id].w) return;
    p[0] = (f32)pco_gpu.rect[0] + x * kx, p[1] = (f32)pco_gpu.rect[1] + y * ky;
    p[2] = p[0] + w * kx, p[3] = p[1] + h * ky;
    uv[0] = sx / tw, uv[1] = sy / th, uv[2] = (sx + sw) / tw, uv[3] = (sy + sh) / th;
    pco_quad_px(id, p, uv, argb);
}

/* A sprite at its own size, as the disc's screens place them. */
static void pco_sprite(int id, int sx, int sy, int ex, int ey, f32 x, f32 y, u32 argb)
{
    pco_cut(id, (f32)sx, (f32)sy, (f32)(ex - sx), (f32)(ey - sy), x, y, (f32)(ex - sx), (f32)(ey - sy), argb);
}

static void pco_fill(f32 x, f32 y, f32 w, f32 h, u32 argb) { pco_cut(PCO_T_WHITE, 0, 0, 1, 1, x, y, w, h, argb); }

/* The whole frame, past the 4:3 screen too. */
static void pco_dim(u32 argb)
{
    f32 p[4] = {0, 0, 0, 0}, uv[4] = {0, 0, 1, 1};
    p[2] = (f32)g_gfx.frame_w, p[3] = (f32)g_gfx.frame_h;
    pco_quad_px(PCO_T_WHITE, p, uv, argb);
}

/* The VS MODE backdrop, its edge columns carried out to the sides of a wider frame. */
static void pco_backdrop(void)
{
    f32 kx = (f32)pco_gpu.rect[2] / 640, side = (f32)pco_gpu.rect[0] / kx + 1;
    pco_dim(0xFF000000u);
    pco_cut(PCO_T_VS, 0.5f, 0, 0, 480, -side, 0, side, 480, 0xFFFFFFFFu);
    pco_cut(PCO_T_VS, 639.5f, 0, 0, 480, 640, 0, side, 480, 0xFFFFFFFFu);
    pco_sprite(PCO_T_VS, 0, 0, 640, 480, 0, 0, 0xFFFFFFFFu);
}

/* Draws (when draw) and measures one line in the game's font: 18 texel cells, 28 a row, each glyph cropped to its
 * own width by the executable's table. */
static f32 pco_line(f32 x, f32 y, f32 scale, u32 argb, const char *s, int draw)
{
    f32 from = x;
    for (; *s; s++) {
        u32 c = (u8)*s;
        if (c < 128 && !pco_font.width[c] && c >= 'a' && c <= 'z') c -= 'a' - 'A';
        if (c >= 128 || !pco_font.width[c] || c == ' ') {
            x += 7 * scale;
            continue;
        }
        f32 w = (f32)pco_font.width[c];
        if (draw)
            pco_cut(PCO_T_FONT, (f32)(pco_font.glyph[c] % 28 * 18 + pco_font.left[c]), (f32)(pco_font.glyph[c] / 28 * 18),
                    w, 18, x, y, w * scale, 18 * scale, argb);
        x += (w + 1) * scale;
    }
    return x - from;
}

/* align: 0 from x, 1 centred on x, 2 ending at x. Shrunk to width when it has one. */
static void pco_text(f32 x, f32 y, f32 width, u32 argb, int align, const char *s)
{
    f32 w = pco_line(0, 0, 1, 0, s, 0), scale = width > 0 && w > width ? width / w : 1.f;
    if (align) x -= w * scale / (align == 1 ? 2.f : 1.f);
    pco_line(x, y + 9 * (1 - scale), scale, argb, s, 1);
}
