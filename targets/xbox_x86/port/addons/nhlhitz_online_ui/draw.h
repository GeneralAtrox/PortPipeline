/* Textured, tinted quads in the 640x480 screen the menus are laid out in, centred in a frame of any shape. Quads go
 * to one constant buffer and the vertex shader picks them by vertex number. Straight alpha. */
enum { HOU_BATCH = 512 };
static const char hou_hlsl[] =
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
    f32 quad[HOU_BATCH][3][4];
} hou_gpu;

static void hou_gpu_release(void)
{
    if (hou_gpu.vs) ID3D11VertexShader_Release(hou_gpu.vs);
    if (hou_gpu.ps) ID3D11PixelShader_Release(hou_gpu.ps);
    if (hou_gpu.cb) ID3D11Buffer_Release(hou_gpu.cb);
    if (hou_gpu.samp) ID3D11SamplerState_Release(hou_gpu.samp);
    if (hou_gpu.blend) ID3D11BlendState_Release(hou_gpu.blend);
    if (hou_gpu.raster) ID3D11RasterizerState_Release(hou_gpu.raster);
    memset(&hou_gpu, 0, sizeof hou_gpu);
    hou_release_views();
}

static int hou_gpu_ready(void)
{
    if (hou_gpu.dev != g_gfx.dev) {
        hou_gpu_release(); /* a new device: everything on the old one goes */
        hou_gpu.dev = g_gfx.dev;
        D3D11_BUFFER_DESC bd = {0};
        bd.ByteWidth = sizeof hou_gpu.quad;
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
        if (!gfx_shaders(hou_hlsl, "hitz online", &hou_gpu.vs, &hou_gpu.ps)) return 0;
        ID3D11Device_CreateBuffer(g_gfx.dev, &bd, NULL, &hou_gpu.cb);
        ID3D11Device_CreateSamplerState(g_gfx.dev, &sd, &hou_gpu.samp);
        ID3D11Device_CreateBlendState(g_gfx.dev, &blend, &hou_gpu.blend);
        ID3D11Device_CreateRasterizerState(g_gfx.dev, &rd, &hou_gpu.raster);
    }
    return hou_gpu.vs && hou_gpu.ps && hou_gpu.cb && hou_gpu.samp && hou_gpu.blend && hou_gpu.raster;
}

/* Over the resolved frame. The renderer sets its own pipeline again afterwards; what it may keep is put back. */
static void hou_begin(void)
{
    ID3D11DeviceContext *c = g_gfx.ctx;
    D3D11_VIEWPORT vp = {0};
    vp.Width = (f32)g_gfx.frame_w, vp.Height = (f32)g_gfx.frame_h, vp.MaxDepth = 1;
    gfx_screen_rect(g_gfx.frame_w, g_gfx.frame_h, g_gfx.wide_k, g_gfx.tall_k, hou_gpu.rect);
    ID3D11DeviceContext_VSGetConstantBuffers(c, 0, 1, &hou_gpu.old_cb);
    ID3D11DeviceContext_PSGetSamplers(c, 0, 1, &hou_gpu.old_samp);
    ID3D11DeviceContext_RSGetState(c, &hou_gpu.old_raster);
    ID3D11DeviceContext_OMSetRenderTargets(c, 1, &g_gfx.frame_rtv, NULL);
    ID3D11DeviceContext_OMSetBlendState(c, hou_gpu.blend, NULL, 0xFFFFFFFFu);
    ID3D11DeviceContext_OMSetDepthStencilState(c, NULL, 0);
    ID3D11DeviceContext_RSSetState(c, hou_gpu.raster);
    ID3D11DeviceContext_RSSetViewports(c, 1, &vp);
    ID3D11DeviceContext_IASetInputLayout(c, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(c, hou_gpu.vs, NULL, 0);
    ID3D11DeviceContext_GSSetShader(c, NULL, NULL, 0);
    ID3D11DeviceContext_PSSetShader(c, hou_gpu.ps, NULL, 0);
    ID3D11DeviceContext_VSSetConstantBuffers(c, 0, 1, &hou_gpu.cb);
    ID3D11DeviceContext_PSSetSamplers(c, 0, 1, &hou_gpu.samp);
    hou_gpu.bound = NULL;
    hou_gpu.count = 0;
}

static void hou_flush(void)
{
    ID3D11DeviceContext *c = g_gfx.ctx;
    D3D11_MAPPED_SUBRESOURCE map;
    if (hou_gpu.count && SUCCEEDED(ID3D11DeviceContext_Map(c, (ID3D11Resource *)hou_gpu.cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &map))) {
        memcpy(map.pData, hou_gpu.quad, hou_gpu.count * sizeof hou_gpu.quad[0]);
        ID3D11DeviceContext_Unmap(c, (ID3D11Resource *)hou_gpu.cb, 0);
        ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &hou_gpu.bound);
        ID3D11DeviceContext_Draw(c, hou_gpu.count * 6, 0);
    }
    hou_gpu.count = 0;
}

static void hou_end(void)
{
    ID3D11DeviceContext *c = g_gfx.ctx;
    ID3D11ShaderResourceView *none = NULL;
    hou_flush();
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &none);
    ID3D11DeviceContext_OMSetRenderTargets(c, 0, NULL, NULL);
    ID3D11DeviceContext_VSSetConstantBuffers(c, 0, 1, &hou_gpu.old_cb);
    ID3D11DeviceContext_PSSetSamplers(c, 0, 1, &hou_gpu.old_samp);
    ID3D11DeviceContext_RSSetState(c, hou_gpu.old_raster);
    if (hou_gpu.old_cb) ID3D11Buffer_Release(hou_gpu.old_cb);
    if (hou_gpu.old_samp) ID3D11SamplerState_Release(hou_gpu.old_samp);
    if (hou_gpu.old_raster) ID3D11RasterizerState_Release(hou_gpu.old_raster);
    hou_gpu.old_cb = NULL, hou_gpu.old_samp = NULL, hou_gpu.old_raster = NULL;
}

/* Corners in frame pixels; colour 0xAARRGGBB. */
static void hou_quad_px(ID3D11ShaderResourceView *srv, const f32 p[4], const f32 uv[4], u32 argb)
{
    if (!srv) return;
    if (srv != hou_gpu.bound || hou_gpu.count == HOU_BATCH) {
        hou_flush();
        hou_gpu.bound = srv;
    }
    f32 (*q)[4] = hou_gpu.quad[hou_gpu.count++];
    f32 fw = (f32)g_gfx.frame_w, fh = (f32)g_gfx.frame_h;
    q[0][0] = p[0] / fw * 2 - 1, q[0][1] = 1 - p[1] / fh * 2;
    q[0][2] = p[2] / fw * 2 - 1, q[0][3] = 1 - p[3] / fh * 2;
    memcpy(q[1], uv, sizeof q[1]);
    q[2][0] = (f32)(argb >> 16 & 255u) / 255, q[2][1] = (f32)(argb >> 8 & 255u) / 255;
    q[2][2] = (f32)(argb & 255u) / 255, q[2][3] = (f32)(argb >> 24) / 255;
}

static void hou_part(ID3D11ShaderResourceView *srv, f32 x, f32 y, f32 w, f32 h, f32 u0, f32 v0, f32 u1, f32 v1, u32 argb)
{
    f32 kx = (f32)hou_gpu.rect[2] / 640, ky = (f32)hou_gpu.rect[3] / 480;
    f32 p[4], uv[4];
    p[0] = (f32)hou_gpu.rect[0] + x * kx, p[1] = (f32)hou_gpu.rect[1] + y * ky;
    p[2] = p[0] + w * kx, p[3] = p[1] + h * ky;
    uv[0] = u0, uv[1] = v0, uv[2] = u1, uv[3] = v1;
    hou_quad_px(srv, p, uv, argb);
}

static void hou_image(int id, f32 x, f32 y, f32 w, f32 h, u32 argb)
{
    hou_part(hou_view(id), x, y, w, h, 0, 0, 1, 1, argb);
}

static void hou_fill(f32 x, f32 y, f32 w, f32 h, u32 argb) { hou_image(HOU_I_WHITE, x, y, w, h, argb); }

/* The whole frame, past the 4:3 screen too. */
static void hou_dim(u32 argb)
{
    f32 p[4] = {0, 0, 0, 0}, uv[4] = {0, 0, 1, 1};
    p[2] = (f32)g_gfx.frame_w, p[3] = (f32)g_gfx.frame_h;
    hou_quad_px(hou_view(HOU_I_WHITE), p, uv, argb);
}

/* The front end's nine-slice frame: a 10-pixel band; the disc has the top-right and bottom-left corners. */
static void hou_panel(f32 x, f32 y, f32 w, f32 h, u32 alpha)
{
    f32 r = x + w, b = y + h;
    const u32 full = 0xFFFFFFFFu;
    const f32 band = 10.f / 16;
    hou_image(HOU_I_BLACK, x + 9, y + 9, w - 18, h - 18, alpha << 24 | 0xFFFFFFu);
    hou_part(hou_view(HOU_I_TOP), r - 16, y, 16, 16, 0, 0, 1, 1, full);
    hou_part(hou_view(HOU_I_TOP), x, y, 16, 16, 1, 0, 0, 1, full);
    hou_part(hou_view(HOU_I_BOTTOM), x, b - 16, 16, 16, 0, 0, 1, 1, full);
    hou_part(hou_view(HOU_I_BOTTOM), r - 16, b - 16, 16, 16, 1, 0, 0, 1, full);
    hou_part(hou_view(HOU_I_HORIZ), x + 16, y, w - 32, 10, 0, 0, 1, band, full);
    hou_part(hou_view(HOU_I_HORIZ), x + 16, b - 10, w - 32, 10, 0, band, 1, 0, full);
    hou_part(hou_view(HOU_I_SIDE), x, y + 16, 10, h - 32, 0, 0, band, 1, full);
    hou_part(hou_view(HOU_I_SIDE), r - 10, y + 16, 10, h - 32, band, 0, 0, 1, full);
}

static const HouGlyph *hou_glyph(const HouFont *f, int ch)
{
    for (;;) {
        for (u32 i = 0; i < f->glyphs; i++)
            if (f->glyph[i].ch == ch) return &f->glyph[i];
        if (ch < 'a' || ch > 'z') return NULL;
        ch -= 'a' - 'A'; /* fixed_scroll has capitals only */
    }
}

/* Draws (when draw) and measures one line; the glyph's kerning list names the characters it tucks in after. */
static f32 hou_line(int font, f32 x, f32 y, f32 scale, u32 argb, const char *s, int draw)
{
    const HouFont *f = &hou_fonts[font - HOU_F_TITLE];
    ID3D11ShaderResourceView *srv = draw ? hou_view(font) : NULL;
    f32 tw = (f32)hou_tex[font].w, th = (f32)hou_tex[font].h, from = x;
    int previous = 0;
    for (; *s; previous = (u8)*s++) {
        const HouGlyph *g = hou_glyph(f, (u8)*s);
        if (!g) {
            x += 6 * scale;
            continue;
        }
        for (u32 k = 0; k < g->kerns && g->first + k < f->kerns; k++)
            if (f->kern[g->first + k].after == (u32)previous) x += f->kern[g->first + k].adjust * scale;
        if (draw)
            hou_part(srv, x + g->offset * scale, y, g->w * scale, g->h * scale, g->x / tw, g->y / th,
                     (g->x + g->w) / tw, (g->y + g->h) / th, argb);
        x += g->advance * scale;
    }
    return x - from;
}

/* align: 0 from x, 1 centred on x, 2 ending at x. */
static void hou_text(int font, f32 x, f32 y, f32 scale, u32 argb, int align, const char *s)
{
    if (align) x -= hou_line(font, 0, 0, scale, 0, s, 0) / (align == 1 ? 2.f : 1.f);
    hou_line(font, x, y, scale, argb, s, 1);
}

/* Centred, shrunk to fit. */
static void hou_text_fit(int font, f32 x, f32 y, f32 width, u32 argb, const char *s)
{
    f32 w = hou_line(font, 0, 0, 1, 0, s, 0);
    hou_text(font, x, y, w > width ? width / w : 1.f, argb, 1, s);
}

/* Centred lines broken at spaces. */
static void hou_paragraph(f32 x, f32 y, f32 width, u32 argb, const char *s)
{
    char line[180];
    while (*s) {
        int fit = 0;
        for (int i = 0; i < (int)sizeof line - 1; i++) {
            if (s[i] && s[i] != ' ') continue;
            memcpy(line, s, (size_t)i);
            line[i] = 0;
            if (fit && hou_line(HOU_F_ITALIC, 0, 0, 1, 0, line, 0) > width) break;
            fit = i;
            if (!s[i]) break;
        }
        if (!fit) fit = (int)strnlen(s, sizeof line - 1);
        memcpy(line, s, (size_t)fit);
        line[fit] = 0;
        hou_text_fit(HOU_F_ITALIC, x, y, width, argb, line);
        y += 24;
        s += fit;
        while (*s == ' ') s++;
    }
}
