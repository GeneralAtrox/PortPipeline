/* Back-buffer operations in host pixels. The render-to-texture surfaces and
 * their UVs, LockRect pitches and CopyRects arguments stay in Xbox pixels. */
static ID3D11ShaderResourceView *s_ms_depth;
static ID3D11RenderTargetView *s_sample_rtv;
static ID3D11VertexShader *s_copy_vs, *s_depth_vs;
static ID3D11PixelShader *s_copy_ps, *s_depth_ps;

static int enhanced_target(void) { return s_back.ms || s_width != s_w || s_height != s_h; }

static void scale_view(D3D11_VIEWPORT *vp)
{
    if (s_width != s_w || s_height != s_h) {
        float sx = (float)s_width / (float)s_w, sy = (float)s_height / (float)s_h;
        vp->TopLeftX *= sx, vp->Width *= sx;
        vp->TopLeftY *= sy, vp->Height *= sy;
    }
}

/* Clip-space scaling before clipping keeps newly visible triangles. Fixed
 * function perspective is explicit in the projection's W column. For shaders
 * and XYZRHW we only have the output positions, so test for varying W.
 * Flat draws use a centred, clipped 4:3 viewport instead of revealing overscan. */
static int perspective(const XbpHv *v, u32 n, int pre)
{
    /* A custom vertex program can leave an unrelated fixed-function
     * projection bound while it emits clip-space UI or a postprocess quad. */
    if (!pre && !(g_xd.vshader & 1u) && g_xd.xf[1][11] != 0 && g_xd.xf[1][15] == 0) return 1;
    for (u32 i = 1; i < n; i++) if (v[i].p[3] != v[0].p[3]) return 1;
    /* A camera-facing sprite has one W, its depth. Flat UI from a program or an orthographic projection has W 1. */
    return !pre && n && v[0].p[3] > 0 && (v[0].p[3] < 0.999f || v[0].p[3] > 1.001f);
}

static float view_ratio(void)
{
    float ratio = g_gfx.wide_k / g_gfx.tall_k;
    if (xbp_display.native_wide) ratio *= 0.75f;
    return ratio;
}

/* Keep fades, tints and letterbox masks over the whole scene: a flat draw that reaches both edges of the axis UI
 * fitting narrows spans the window along it. A textured one qualifies only if it is one black: modulated, it stays
 * black, so nothing visible is stretched. */
static int covers_screen(const XbpHv *v, u32 n, int textured)
{
    int axis = view_ratio() < 1;
    unsigned sides = 0;
    for (u32 i = 0; i < n; i++) {
        float w = v[i].p[3] * 0.99f, a = v[i].p[axis];
        if (textured && ((v[i].c & 0xFFFFFFu) || v[i].c != v[0].c)) return 0;
        if (w > 0 && (a <= -w || a >= w)) sides |= 1u << (a > 0);
    }
    return sides == 3;
}

/* Both projection widening and UI fitting reduce one axis. Occlusion
 * counts are measured in guest pixels, before that transform and MSAA. */
static double query_density(int fitted)
{
    double scale = (double)s_width * s_height * s_samples / ((double)s_w * s_h);
    double ratio = fitted ? view_ratio() : 1.0;
    return scale * (ratio > 1.0 ? 1.0 / ratio : ratio);
}

static void fit_ui(D3D11_VIEWPORT *vp)
{
    float ratio = view_ratio();
    if (ratio > 1) {
        vp->TopLeftX = (vp->TopLeftX - (float)s_width / 2) / ratio + (float)s_width / 2;
        vp->Width /= ratio;
    } else if (ratio < 1) {
        vp->TopLeftY = (vp->TopLeftY - (float)s_height / 2) * ratio + (float)s_height / 2;
        vp->Height *= ratio;
    }
}

static void widen_projection(XbpHv *dst, const XbpHv *src, u32 n, int pre)
{
    float ratio = view_ratio();
    float sx = ratio > 1 ? 1 / ratio : 1, sy = ratio < 1 ? ratio : 1;
    float cx = 0, cy = 0;
    if (pre && g_xd.vp[2] > 0 && g_xd.vp[3] > 0) {
        cx = (2 * g_xd.vp[0] + g_xd.vp[2]) / (float)s_w - 1;
        cy = 1 - (2 * g_xd.vp[1] + g_xd.vp[3]) / (float)s_h;
    }
    for (u32 i = 0; i < n; i++) {
        dst[i].p[0] = src[i].p[0] * sx + cx * (1 - sx) * src[i].p[3];
        dst[i].p[1] = src[i].p[1] * sy + cy * (1 - sy) * src[i].p[3];
    }
}

static void resolve_color(ColorSurface *color)
{
    if (!color->ms || !color->dirty) return;
    color->dirty = 0;
    ID3D11DeviceContext_OMSetRenderTargets(g_gfx.ctx, 0, NULL, NULL);
    s_bound_rtv = NULL, s_bound_dsv = NULL;
    ID3D11DeviceContext_ResolveSubresource(g_gfx.ctx, (ID3D11Resource *)color->resolved, 0,
        (ID3D11Resource *)color->ms, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
}

/* Copy shaders preserve alpha, unlike the present shader. A multisampled
 * depth buffer cannot use ResolveSubresource. Select sample zero per pixel. */
#define COPY_VERTEX \
    "float4 vs_main(uint id:SV_VertexID,out float2 uv:TEXCOORD0):SV_Position {" \
    "uv=float2((id<<1)&2,id&2);return float4(uv*float2(2,-2)+float2(-1,1),0,1);}\n"
static const char copy_shader[] = COPY_VERTEX
    "Texture2D tex; SamplerState ss;"
    "float4 ps_main(float4 p:SV_Position,float2 uv:TEXCOORD0):SV_Target{return tex.Sample(ss,uv);}";
static const char depth_shader[] = COPY_VERTEX
    "Texture2DMS<float> tex;"
    "float ps_main(float4 p:SV_Position):SV_Target{return tex.Load(int2(p.xy),0);}";
#undef COPY_VERTEX

static void blit_view(ID3D11RenderTargetView *target, ID3D11ShaderResourceView *source, D3D11_VIEWPORT vp,
                      ID3D11VertexShader *vs, ID3D11PixelShader *ps, ID3D11BlendState *blend)
{
    ID3D11DeviceContext *c = g_gfx.ctx;
    ID3D11ShaderResourceView *none[8] = {NULL};
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 8, none);
    ID3D11DeviceContext_OMSetRenderTargets(c, 1, &target, NULL);
    ID3D11DeviceContext_OMSetBlendState(c, blend, NULL, ~0u);
    ID3D11DeviceContext_OMSetDepthStencilState(c, NULL, 0);
    ID3D11DeviceContext_RSSetState(c, NULL);
    ID3D11DeviceContext_RSSetViewports(c, 1, &vp);
    ID3D11DeviceContext_IASetInputLayout(c, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(c, vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(c, ps, NULL, 0);
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &source);
    ID3D11DeviceContext_PSSetSamplers(c, 0, 1, &s_samp[2][2][0]);
    ID3D11DeviceContext_Draw(c, 3, 0);
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, none);
    ID3D11DeviceContext_OMSetRenderTargets(c, 0, NULL, NULL);
    memset(s_bound_srv, 0, sizeof s_bound_srv);
    s_bound_rtv = NULL, s_bound_dsv = NULL, s_draw_pipeline_bound = 0;
}

static void blit(ID3D11RenderTargetView *target, ID3D11ShaderResourceView *source, u32 w, u32 h,
                 ID3D11VertexShader *vs, ID3D11PixelShader *ps)
{
    D3D11_VIEWPORT vp = {0, 0, (float)w, (float)h, 0, 1};
    blit_view(target, source, vp, vs, ps, NULL);
}

/* The resolved local frame uses the same 640x480 canvas as menu input.
 * Draw only from xbp_local.overlay, under the existing graphics lock. */
void xbp_local_sprite(void *view, void *blend, float x, float y, float w, float h)
{
    if (!s_copy_ps && !gfx_shaders(copy_shader, "xbp_copy", &s_copy_vs, &s_copy_ps)) return;
    u32 r[4];
    gfx_screen_rect(g_gfx.frame_w, g_gfx.frame_h, g_gfx.wide_k, g_gfx.tall_k, r);
    float sx = (float)r[2] / 640, sy = (float)r[3] / 480;
    D3D11_VIEWPORT vp = {(float)r[0] + x*sx, (float)r[1] + y*sy, w*sx, h*sy, 0, 1};
    blit_view(g_gfx.frame_rtv, view, vp, s_copy_vs, s_copy_ps, blend);
}

static int make_depth_sample(ID3D11Texture2D **sample, ID3D11ShaderResourceView **srv)
{
    D3D11_TEXTURE2D_DESC tex;
    D3D11_SHADER_RESOURCE_VIEW_DESC view = {0};
    ID3D11Texture2D_GetDesc(s_ds, &tex);
    tex.SampleDesc.Count = 1;
    tex.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    tex.Format = DXGI_FORMAT_R32_FLOAT;
    view.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
    if (!s_depth_ps && !gfx_shaders(depth_shader, "xbp_depth", &s_depth_vs, &s_depth_ps)) return 0;
    if (!s_ms_depth && FAILED(ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)s_ds, &view, &s_ms_depth))) return 0;
    if (!*sample && FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &tex, NULL, sample))) return 0;
    if (!s_sample_rtv && FAILED(ID3D11Device_CreateRenderTargetView(g_gfx.dev, (ID3D11Resource *)*sample, NULL, &s_sample_rtv))) return 0;
    return SUCCEEDED(ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)*sample, NULL, srv));
}

static void resolve_depth(void)
{
    blit(s_sample_rtv, s_ms_depth, s_width, s_height, s_depth_vs, s_depth_ps);
}

static ID3D11Texture2D *native_color(ColorSurface *color)
{
    D3D11_TEXTURE2D_DESC tex;
    if (!enhanced_target()) return color->resolved;
    resolve_color(color);
    if (s_width == s_w && s_height == s_h) return color->resolved;
    ID3D11Texture2D_GetDesc(color->resolved, &tex);
    tex.Width = s_w, tex.Height = s_h;
    if (!s_copy_ps && !gfx_shaders(copy_shader, "xbp_copy", &s_copy_vs, &s_copy_ps)) return NULL;
    if (!color->native && FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &tex, NULL, &color->native))) return NULL;
    if (!color->native_rtv && FAILED(ID3D11Device_CreateRenderTargetView(g_gfx.dev, (ID3D11Resource *)color->native, NULL, &color->native_rtv))) return NULL;
    if (!color->native_srv && FAILED(ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)color->native, NULL, &color->native_srv))) return NULL;
    blit(color->native_rtv, color->srv, s_w, s_h, s_copy_vs, s_copy_ps);
    return color->native;
}

static ColorSurface *target_color(u32 surface, int create);

void xbp_gpu_readback(u32 surface, u32 address, u32 pitch)
{
    D3D11_TEXTURE2D_DESC d;
    D3D11_MAPPED_SUBRESOURCE map;
    ID3D11Texture2D *staging = NULL, *src;
    u8 *data;
#ifndef XBP_GPU_REPLAY
    /* Keep the guest backing store and any CPU writes in lockstep.
     * Host pixels differ even at the same internal resolution. */
    if (xbp_deterministic_clock) return;
#endif
    if (!s_ok || pitch < s_w * 4 || pitch > XBP_RAM_SIZE / s_h ||
        (data = xbp_ram(address, pitch * s_h)) == NULL) return;
    gfx_lock();
    ColorSurface *color = target_color(surface, 0);
    if (color && (src = native_color(color)) != NULL) {
        ID3D11Texture2D_GetDesc(src, &d);
        d.Usage = D3D11_USAGE_STAGING, d.BindFlags = 0, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (SUCCEEDED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &staging))) {
            ID3D11DeviceContext_CopyResource(g_gfx.ctx, (ID3D11Resource *)staging, (ID3D11Resource *)src);
            if (SUCCEEDED(ID3D11DeviceContext_Map(g_gfx.ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &map))) {
                for (u32 y = 0; y < s_h; y++) {
                    const u8 *row = (const u8 *)map.pData + y * map.RowPitch;
                    u8 *out = data + y * pitch;
                    for (u32 x = 0; x < s_w * 4; x += 4) {
                        out[x] = row[x+2], out[x+1] = row[x+1], out[x+2] = row[x], out[x+3] = 255;
                    }
                }
                ID3D11DeviceContext_Unmap(g_gfx.ctx, (ID3D11Resource *)staging, 0);
            }
            ID3D11Texture2D_Release(staging);
        }
    }
    gfx_unlock();
}
