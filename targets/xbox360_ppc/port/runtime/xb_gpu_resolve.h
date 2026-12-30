static ID3D11PixelShader *resolve_clamp_shader(void)
{
    static ID3D11PixelShader *ps;
    if (!ps) {
        const char *src =
            "Texture2D t : register(t0); cbuffer Scale : register(b3) { float4 k; float4 region; };"
            "float4 main(float4 p : SV_Position) : SV_Target {"
            " float4 c = t.Load(int3(p.xy + region.xy, 0));"
            " if (k.z > 0) c.a = round(saturate(c.a) * 3) / 3;"
            " if (k.y > 0) c = float4(clamp(c.rgb, 0, k.y), saturate(c.a));"
            " return saturate(c * k.x); }";
        ID3DBlob *code = compile(src, "ps_5_0", "clamped resolve");
        HRESULT hr = ID3D11Device_CreatePixelShader(s_dev, ID3D10Blob_GetBufferPointer(code),
                                                   ID3D10Blob_GetBufferSize(code), 0, &ps);
        ID3D10Blob_Release(code);
        if (FAILED(hr)) gpu_fail("clamped resolve ps", hr);
    }
    return ps;
}

/* A resolve needs a fullscreen draw, but ordinary draws bind their own
 * shaders, input and raster state. Leave those bindings dirty for the next
 * draw. Preserve outputs and viewport (including a rejected guest viewport's
 * previous value), and blend because present can consume it before a draw. */
/* XB_RESOLVE_KEEP (on by default; =0 every draw state set again after a blit, as before): the filter (XB_SET_FILTER) told what a blit left on the
 * context, so the next draw sets those states only. A frame of many resolves set some 30 states again after each. The destination was unbound from
 * every slot it was read through when it became the target. XB_SET_FILTER_CHECK=1 compares the filter with the context (none differing is the proof) */
static int resolve_reads(ID3D11ShaderResourceView *view, const XbHostTex *dst)
{
    ID3D11Resource *r = 0;
    if (!view) return 0;
    if (view == dst->srv) return 1;
    ID3D11View_GetResource((ID3D11View *)view, &r);
    if (r) ID3D11Resource_Release(r);
    return r == (ID3D11Resource *)dst->tex;
}

static void resolve_filter(const XbHostTex *dst, ID3D11PixelShader *ps)
{
    static int keep = -1;
    unsigned i;
    if (keep < 0) { const char *e = getenv("XB_RESOLVE_KEEP"); keep = !(e && e[0] == '0'); }
    if (!keep) s_sf.valid = 0;
    if (!s_sf.valid) return;
    s_dirty_tex |= 0x1ffffu;
    s_output_valid = 0;
    s_sf.rs = s_raster, s_sf.ds = s_depth_off, s_sf.sref = 0;
    s_sf.topo = D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST, s_sf.il = 0;
    s_sf.vs = s_blit_vs, s_sf.gs = 0, s_sf.ps = ps;
    s_sf.srv[0] = 0;
    for (i = 1; i < XB_TEX_SLOTS; i++)
        if (resolve_reads(s_sf.srv[i], dst)) s_sf.srv[i] = 0;
#ifdef XB_VERTEX_UPLOAD
    for (i = 0; i < 16; i++)
        if ((s_sf.vertex_slots >> i & 1u) && resolve_reads(s_sf.vertex_view[i], dst)) s_sf.vertex_slots &= ~(1u << i);
#endif
}

static void resolve_blit(XbHostTex *src, XbHostTex *dst, const D3D11_VIEWPORT *viewport, const float k[8], ID3D11PixelShader *ps)
{
    ID3D11RenderTargetView *targets[4];
    ID3D11DepthStencilView *depth;
    ID3D11BlendState *blend = s_sf.bs;
    float factor[4];
    UINT mask = 0xffffffffu, nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    D3D11_VIEWPORT previous[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    ID3D11ShaderResourceView *none = 0;
    int get_targets = !s_sf.tgt_valid, get_blend = !s_sf.blend_valid;
    unsigned i;

    if (get_targets) ID3D11DeviceContext_OMGetRenderTargets(s_ctx, 4, targets, &depth);
    else memcpy(targets, s_sf.rtv, sizeof targets), depth = s_sf.dsv;
    if (get_blend) ID3D11DeviceContext_OMGetBlendState(s_ctx, &blend, factor, &mask);
    else memcpy(factor, s_sf.bf, sizeof factor);
    if (s_sf.tgt_valid && s_sf.vp.MinDepth <= s_sf.vp.MaxDepth &&
        s_sf.vp.Width <= D3D11_VIEWPORT_BOUNDS_MAX && s_sf.vp.Height <= D3D11_VIEWPORT_BOUNDS_MAX) {
        previous[0] = s_sf.vp;
        nvp = 1;
    } else ID3D11DeviceContext_RSGetViewports(s_ctx, &nvp, previous);

    if (!cb_fill(s_scale_cb, k, 8 * sizeof *k))
        xb_stop("d3d_resolve", "could not map resolve constants", 0);
    ID3D11DeviceContext_OMSetRenderTargets(s_ctx, 1, &dst->rtv, 0);
    ID3D11DeviceContext_RSSetViewports(s_ctx, 1, viewport);
    ID3D11DeviceContext_RSSetState(s_ctx, s_raster);
    ID3D11DeviceContext_OMSetBlendState(s_ctx, 0, 0, 0xffffffffu);
    ID3D11DeviceContext_OMSetDepthStencilState(s_ctx, s_depth_off, 0);
    ID3D11DeviceContext_PSSetShaderResources(s_ctx, 0, 1, &src->srv);
    ID3D11DeviceContext_PSSetConstantBuffers(s_ctx, 3, 1, &s_scale_cb);
    ID3D11DeviceContext_IASetPrimitiveTopology(s_ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_IASetInputLayout(s_ctx, 0);
    ID3D11DeviceContext_VSSetShader(s_ctx, s_blit_vs, 0, 0);
    ID3D11DeviceContext_GSSetShader(s_ctx, 0, 0, 0);
    ID3D11DeviceContext_PSSetShader(s_ctx, ps, 0, 0);
    ID3D11DeviceContext_Draw(s_ctx, 3, 0);
    ID3D11DeviceContext_PSSetShaderResources(s_ctx, 0, 1, &none);

    ID3D11DeviceContext_OMSetRenderTargets(s_ctx, 4, targets, depth);
    ID3D11DeviceContext_RSSetViewports(s_ctx, nvp, previous);
    ID3D11DeviceContext_OMSetBlendState(s_ctx, blend, factor, mask);
    resolve_filter(dst, ps);
    if (get_targets) {
        for (i = 0; i < 4; i++)
            if (targets[i]) ID3D11RenderTargetView_Release(targets[i]);
        if (depth) ID3D11DepthStencilView_Release(depth);
    }
    if (get_blend && blend) ID3D11BlendState_Release(blend);
}

static int s_box_fmt = -1;   /* xb_gpu_resolve_box's destination guest format, for fcap_resolve */

/* Blit between host textures, using the overlap when the guest target was rounded up to tiles. */
static void resolve_region(XbHostTex *src, XbHostTex *dst, int bias, u32 guest, XbResolveMode mode,
                           const D3D11_BOX *box, UINT x, UINT y, unsigned alias_half)
{
    int clamp = (mode & XB_RESOLVE_CLAMP) != 0, unorm8 = (mode & XB_RESOLVE_UNORM8) != 0;
    if (!src->depth && !src->alpha2 && src->format == dst->format && !clamp && !unorm8 && (!bias || getenv("XB_RESOLVE_UNSCALED"))) {
        ID3D11DeviceContext_CopySubresourceRegion(s_ctx, (ID3D11Resource *)dst->tex, 0, x, y, 0, (ID3D11Resource *)src->tex, 0, box);
    } else if (src != dst) {
        const char *flip = src->depth ? getenv("XB_DEPTH_RESOLVE_FLIP") : 0;
        float k[8] = {
            xenos_exp_bias_factor(bias), xb_cogbox_7e3() ? XENOS_7E3_MAX : 0.0f,
            (float)(src->depth ? (flip ? flip[0] == '1' : src->zconv) : src->alpha2), (float)unorm8,
            (float)box->left - x, (float)box->top - y, alias_half * s_scale, (float)src->w,
        };
        D3D11_VIEWPORT viewport = {(FLOAT)x, (FLOAT)y, (FLOAT)(box->right - box->left), (FLOAT)(box->bottom - box->top), 0, 1};
        static int said_7e3;
        if (!dst->rtv || !src->srv) xb_stop("d3d_resolve", "a scaled resolve between host textures without the views it needs", (u32)bias);
        if (k[1] > 0 && !said_7e3++) port_log("d3d resolve (XB_COGBOX_7E3=1): the source clamped to the 7e3 range 0..%g before the exponent bias %d\n", k[1], bias);
        resolve_blit(src, dst, &viewport, k, src->depth ? s_zcopy_ps : clamp ? resolve_clamp_shader() : s_scale_ps);
    } else {
        static int said_self;
        if (!said_self++) port_log("d3d resolve of a target into itself with exponent bias %d: left unscaled\n", bias);
    }
    if (g_fcap_on) fcap_resolve(src, dst, bias, guest, mode, box, x, y);
}

static void resolve_overlap(XbHostTex *src, XbHostTex *dst, int bias, u32 guest, XbResolveMode mode, unsigned alias_half)
{
    D3D11_BOX box = {0, 0, 0, 0, 0, 1};
    static int said;
    gpu_init();
    if (!src || !dst || !src->tex || !dst->tex) xb_stop("d3d_resolve", "a resolve with a missing host surface", 0);
    box.right = src->w < dst->w ? src->w : dst->w;
    box.bottom = src->h < dst->h ? src->h : dst->h;
    if ((src->w != dst->w || src->h != dst->h) && !said++) port_log("d3d resolve %ux%u into %ux%u\n", src->w, src->h, dst->w, dst->h);
    resolve_region(src, dst, bias, guest, mode, &box, 0, 0, alias_half);
}

void xb_gpu_resolve(XbHostTex *src, XbHostTex *dst, int bias, u32 guest, XbResolveMode mode)
{
    resolve_overlap(src, dst, bias, guest, mode, 0);
}

/* A colour resolve of a source box to a destination point in host pixels (xb_gpu_replay_dv.c's boxed resolves); guest_fmt is the
 * destination's guest format, which the capture's picture of it (fcap_resolve_image) needs and the replay has no guest texture to read */
void xb_gpu_resolve_box(XbHostTex *src, XbHostTex *dst, int bias, XbResolveMode mode, const unsigned box[4], unsigned x, unsigned y, int guest_fmt)
{
    D3D11_BOX b = {box[0], box[1], 0, box[2], box[3], 1};
    gpu_init();
    if (!src || !dst || !src->tex || !dst->tex) xb_stop("d3d_resolve", "a resolve with a missing host surface", 0);
    if (b.right > src->w) b.right = src->w;
    if (b.bottom > src->h) b.bottom = src->h;
    if (x >= dst->w || y >= dst->h) return;
    if (b.right > b.left + dst->w - x) b.right = b.left + dst->w - x;
    if (b.bottom > b.top + dst->h - y) b.bottom = b.top + dst->h - y;
    s_box_fmt = guest_fmt;
    if (b.right > b.left && b.bottom > b.top) resolve_region(src, dst, bias, 0, mode, &b, x, y, 0);
    s_box_fmt = -1;
}

void xb_gpu_resolve_depth(XbHostTex *src, XbHostTex *dst, u32 guest, unsigned alias_half)
{
    resolve_overlap(src, dst, 0, guest, XB_RESOLVE_DEFAULT, alias_half);
#ifdef XB_SHADOW_PACK_VS
    s_pack_depth = dst;
    s_pack_frame = s_frames;
#endif
}

static UINT resolve_coord(u32 address, UINT limit, float scale)
{
    int coord = (int)rd32(address);
    float scaled = coord * scale + 0.5f;
    return scaled <= 0 ? 0 : scaled >= limit ? limit : (UINT)scaled;
}

void xb_gpu_resolve_rect(XbHostTex *src, XbHostTex *dst, int bias, u32 guest, XbResolveMode mode, u32 rect, u32 point)
{
    gpu_init();
    if (!src || !dst || !src->tex || !dst->tex) xb_stop("d3d_resolve", "a resolve with a missing host surface", guest);
    UINT x = point ? resolve_coord(point, dst->w, s_scale) : 0;
    UINT y = point ? resolve_coord(point + 4, dst->h, s_scale_y) : 0;
    D3D11_BOX box = {0, 0, 0, src->w, src->h, 1};
    if (rect) {
        box.left = resolve_coord(rect, src->w, s_scale);
        box.top = resolve_coord(rect + 4, src->h, s_scale_y);
        box.right = resolve_coord(rect + 8, src->w, s_scale);
        box.bottom = resolve_coord(rect + 12, src->h, s_scale_y);
    }
    if (box.right > box.left + dst->w - x) box.right = box.left + dst->w - x;
    if (box.bottom > box.top + dst->h - y) box.bottom = box.top + dst->h - y;
    if (box.right > box.left && box.bottom > box.top) resolve_region(src, dst, bias, guest, mode, &box, x, y, 0);
}

#include "xb_gpu_resolve_cube.h"

/* A stacked fetch uses the shader's three-coordinate instruction. D3D11
 * returns zero when a Texture3D declaration receives a Texture2D SRV.
 * Keep the normal 2D result for 2D fetches, and blit that exact result
 * into the selected W slice without repeating the resolve's gain/clamp. */
void xb_gpu_stack_slice(XbHostTex *base, unsigned slice, unsigned count)
{
    typedef struct { XbHostTex volume; ID3D11RenderTargetView *views[64]; } Stack;
    if (!base || !base->tex || !base->srv || slice >= count || count > 64 ||
        base->w > D3D11_REQ_TEXTURE3D_U_V_OR_W_DIMENSION || base->h > D3D11_REQ_TEXTURE3D_U_V_OR_W_DIMENSION) return;
    Stack *stack = (Stack *)base->stack;
    if (!stack) {
        stack = (Stack *)calloc(1, sizeof *stack);
        if (!stack) xb_stop("d3d_host", "no memory for a resolved stack", count);
        base->stack = &stack->volume;
    }
    XbHostTex *v = &stack->volume;
    if (!v->vol || v->w != base->w || v->h != base->h || v->format != base->format || v->vd != count) {
        for (unsigned i = 0; i < v->vd; ++i)
            if (stack->views[i]) ID3D11RenderTargetView_Release(stack->views[i]);
        if (v->srv) ID3D11ShaderResourceView_Release(v->srv);
        if (v->vol) ID3D11Texture3D_Release(v->vol);
        memset(stack, 0, sizeof *stack);
        D3D11_TEXTURE3D_DESC d = {0};
        d.Width = v->w = base->w;
        d.Height = v->h = base->h;
        d.Depth = v->vd = count;
        d.MipLevels = 1;
        v->format = base->format;
        d.Format = (DXGI_FORMAT)v->format;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        HRESULT hr = ID3D11Device_CreateTexture3D(s_dev, &d, NULL, &v->vol);
        if (FAILED(hr)) gpu_fail("resolved texture stack", hr);
        hr = ID3D11Device_CreateShaderResourceView(s_dev, (ID3D11Resource *)v->vol, NULL, &v->srv);
        if (FAILED(hr)) gpu_fail("resolved stack SRV", hr);
    }
    if (!stack->views[slice]) {
        D3D11_RENDER_TARGET_VIEW_DESC d = {0};
        d.Format = (DXGI_FORMAT)v->format;
        d.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE3D;
        d.Texture3D.FirstWSlice = slice;
        d.Texture3D.WSize = 1;
        HRESULT hr = ID3D11Device_CreateRenderTargetView(s_dev, (ID3D11Resource *)v->vol, &d, &stack->views[slice]);
        if (FAILED(hr)) gpu_fail("resolved stack slice", hr);
        port_log("d3d resolved stack %ux%u slice %u of %u\n", v->w, v->h, slice, count);
    }
    XbHostTex view = {0};
    view.rtv = stack->views[slice];
    D3D11_VIEWPORT viewport = {0, 0, (FLOAT)v->w, (FLOAT)v->h, 0, 1};
    float k[8] = {1};
    resolve_blit(base, &view, &viewport, k, s_scale_ps);
}

/* Scaling by a power of two commutes with filtering a linear colour resolve.
 * Keep the source intact for other slots and subsequent unscaled reads.
 * Two scratch views per slot let full and reduced sizes alternate without
 * allocating each draw. Refresh on every bind since resolves reuse storage. */
XbHostTex *xb_gpu_fetch_scaled(unsigned slot, XbHostTex *src, int exponent)
{
    static XbHostTex views[XB_TEX_SLOTS][2];
    XbHostTex *view = views[slot];
    float k[8] = {xenos_exp_bias_factor(exponent)};
    D3D11_VIEWPORT vp = {0, 0, (FLOAT)src->w, (FLOAT)src->h, 0, 1};
    if (src->cube || src->depth || !src->tex || src->format != DXGI_FORMAT_R16G16B16A16_FLOAT) return src;
    if (view->tex && (view->w != src->w || view->h != src->h)) view++;
    if (!view->tex || view->w != src->w || view->h != src->h) {
        D3D11_TEXTURE2D_DESC d;
        ID3D11Texture2D_GetDesc(src->tex, &d);
        release_resolved_view(view);
        make_resolved_view(view, d, src->w, src->h);
    }
    resolve_blit(src, view, &vp, k, s_scale_ps);
    return view;
}
