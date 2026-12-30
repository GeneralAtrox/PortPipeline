/* The Scrubber's side of draw-id picking (scrub_pick.h): statistics after the frame, the 1 x 1 probe, the overlay,
 * selection, the BMPs and the headless options. What capture.json says of the picks is scrub_pick_dump.c's. */
#include <stdlib.h>
#include <string.h>
#include "scrub_pick_int.h"
#include "scrub_pick_hlsl.h"
#include "frame_diag.h"

#define SP_RELEASE(p) ((void)((p) ? (((IUnknown *)(p))->lpVtbl->Release((IUnknown *)(p)), (p) = NULL, 0) : 0))

static ID3D11RasterizerState *g_rs;
static int g_shot_vb, g_shot_age = -1, g_shot_armed, g_want_pick, g_pick_given, g_pick_x, g_pick_y, g_pick_layer;

void scrub_pick_release_view(void)
{
    SP_RELEASE(g_sp.ov_srv), SP_RELEASE(g_sp.ov_rtv), SP_RELEASE(g_sp.ov_tex);
    SP_RELEASE(g_sp.probe_stage), SP_RELEASE(g_sp.rgba_stage);
    SP_RELEASE(g_sp.ov_vs), SP_RELEASE(g_sp.ov_ps), SP_RELEASE(g_sp.ov_cb), SP_RELEASE(g_rs);
    g_sp.ov_w = g_sp.ov_h = 0;
}

static u32 to_frame_x(u32 cx) { return g_sp.vx + (u32)((u64)cx * g_sp.vw / g_sp.cw); }
static u32 to_frame_y(u32 cy) { return g_sp.vy + (u32)((u64)cy * g_sp.vh / g_sp.ch); }

int scrub_pick_stats(void)
{
    ID3D11DeviceContext *c = g_gfx.ctx;
    D3D11_MAPPED_SUBRESOURCE m;
    UINT counts = ~0u, size[4] = {g_sp.cw, g_sp.ch, 0, 0};
    ID3D11ShaderResourceView *none[3] = {0};
    ID3D11UnorderedAccessView *nouav = NULL;
    ID3D11DeviceContext_CopyResource(c, (ID3D11Resource *)g_sp.stats, (ID3D11Resource *)g_sp.stats_init);
    ID3D11DeviceContext_UpdateSubresource(c, (ID3D11Resource *)g_sp.cs_cb, 0, NULL, size, 0, 0);
    ID3D11DeviceContext_CSSetShader(c, g_sp.cs, NULL, 0);
    ID3D11DeviceContext_CSSetConstantBuffers(c, 0, 1, &g_sp.cs_cb);
    ID3D11DeviceContext_CSSetShaderResources(c, 0, 3, g_sp.srv);
    ID3D11DeviceContext_CSSetUnorderedAccessViews(c, 0, 1, &g_sp.stats_uav, &counts);
    ID3D11DeviceContext_Dispatch(c, (g_sp.cw + 15) / 16, (g_sp.ch + 15) / 16, 1);
    ID3D11DeviceContext_CSSetUnorderedAccessViews(c, 0, 1, &nouav, &counts);
    ID3D11DeviceContext_CSSetShaderResources(c, 0, 3, none);
    ID3D11DeviceContext_CSSetShader(c, NULL, NULL, 0);
    ID3D11DeviceContext_CopyResource(c, (ID3D11Resource *)g_sp.stats_stage, (ID3D11Resource *)g_sp.stats);
    if (FAILED(ID3D11DeviceContext_Map(c, (ID3D11Resource *)g_sp.stats_stage, 0, D3D11_MAP_READ, 0, &m))) return 0;
    for (u32 id = 1; id <= g_sp.ndraw; id++) {
        const u32 *s = (const u32 *)m.pData + id * 5u;
        ScrubDrawInfo *d = &g_sp.info[id - 1];
        d->pixel_count = s[0];
        if (!s[0]) continue;
        d->bbox[0] = to_frame_x(s[1]), d->bbox[1] = to_frame_y(s[2]);
        d->bbox[2] = to_frame_x(s[3] + 1u) - 1u, d->bbox[3] = to_frame_y(s[4] + 1u) - 1u;
    }
    ID3D11DeviceContext_Unmap(c, (ID3D11Resource *)g_sp.stats_stage, 0);
    return 1;
}

const ScrubDrawInfo *scrub_pick_draw_info(u32 id) { return g_sp.have && id && id <= g_sp.ndraw ? &g_sp.info[id - 1] : NULL; }
void scrub_pick_hover(u32 id) { g_sp.hover = id; }

/* Hover the nearest overlay or mesh first. Full-screen post draws remain
 * selectable after the opaque writer, newest first, regardless of depth.
 * The opaque draw the writer covered sits between the two. */
static u32 layer_key(const ScrubHitLayer *l)
{
    if (l->under) return 1u << 15;
    if (l->pass_type == SCRUB_POST) return l->draw_id;
    if (l->pass_type == SCRUB_OPAQUE) return 1u << 16;
    return (1u << 24) | ((g_sp.near_high ? l->depth : 255u - l->depth) << 16) | l->draw_id;
}

/* The finished frame's own colour at the pixel, from its native copy. Under gfx_lock. */
static void probe_colour(int fx, int fy, ScrubHitStack *out)
{
    ID3D11DeviceContext *c = g_gfx.ctx;
    D3D11_MAPPED_SUBRESOURCE m;
    D3D11_BOX box = {(UINT)fx, (UINT)fy, 0, (UINT)fx + 1, (UINT)fy + 1, 1};
    if (!g_sp.snap.tex || (u32)fx >= g_sp.snap.w || (u32)fy >= g_sp.snap.h) return;
    if (!g_sp.rgba_stage) {
        D3D11_TEXTURE2D_DESC d;
        ID3D11Texture2D_GetDesc(g_sp.snap.tex, &d);
        d.Width = d.Height = d.MipLevels = d.ArraySize = 1;
        d.Usage = D3D11_USAGE_STAGING, d.BindFlags = d.MiscFlags = 0, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &g_sp.rgba_stage))) return;
    }
    ID3D11DeviceContext_CopySubresourceRegion(c, (ID3D11Resource *)g_sp.rgba_stage, 0, 0, 0, 0, (ID3D11Resource *)g_sp.snap.tex, 0, &box);
    if (FAILED(ID3D11DeviceContext_Map(c, (ID3D11Resource *)g_sp.rgba_stage, 0, D3D11_MAP_READ, 0, &m))) return;
    memcpy(out->rgba, m.pData, 4);
    out->have_rgba = 1;
    ID3D11DeviceContext_Unmap(c, (ID3D11Resource *)g_sp.rgba_stage, 0);
}

/* The staging texture's slices: every target's, in SP_ order. */
enum { AT_STACK = 2, AT_DEPTH = AT_STACK + SCRUB_STACK, AT_PREV = AT_DEPTH + SP_DEPTHS, PROBE_SLICES };

int scrub_pick_probe(int fx, int fy, ScrubHitStack *out)
{
    static const u32 slices[SP_TARGETS] = {1, 1, SCRUB_STACK, SP_DEPTHS, 1};
    ID3D11DeviceContext *c = g_gfx.ctx;
    D3D11_MAPPED_SUBRESOURCE m;
    u32 tok[PROBE_SLICES], at_slice = 0;
    int cx, cy;
    memset(out, 0, sizeof *out);
    if (!g_sp.have || fx < (int)g_sp.vx || fy < (int)g_sp.vy || fx >= (int)(g_sp.vx + g_sp.vw) || fy >= (int)(g_sp.vy + g_sp.vh)) return 0;
    cx = (int)((u64)(fx - (int)g_sp.vx) * g_sp.cw / g_sp.vw), cy = (int)((u64)(fy - (int)g_sp.vy) * g_sp.ch / g_sp.vh);
    if (!g_sp.probe_stage) {
        D3D11_TEXTURE2D_DESC d = {1, 1, 1, PROBE_SLICES, DXGI_FORMAT_R32_UINT, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
        if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &g_sp.probe_stage))) return 0;
    }
    D3D11_BOX box = {(UINT)cx, (UINT)cy, 0, (UINT)cx + 1, (UINT)cy + 1, 1};
    gfx_lock();
    for (u32 t = 0; t < SP_TARGETS; t++)
        for (u32 k = 0; k < slices[t]; k++) /* the depth's bits: R32_FLOAT and R32_UINT copy to each other */
            ID3D11DeviceContext_CopySubresourceRegion(c, (ID3D11Resource *)g_sp.probe_stage, at_slice++, 0, 0, 0, (ID3D11Resource *)g_sp.tex[t], k, &box);
    for (u32 i = 0; i < PROBE_SLICES; i++) {
        tok[i] = 0;
        if (SUCCEEDED(ID3D11DeviceContext_Map(c, (ID3D11Resource *)g_sp.probe_stage, i, D3D11_MAP_READ, 0, &m))) {
            tok[i] = *(const u32 *)m.pData;
            ID3D11DeviceContext_Unmap(c, (ID3D11Resource *)g_sp.probe_stage, i);
        }
    }
    probe_colour(fx, fy, out);
    gfx_unlock();
    /* the opaque writer, the stack in front of it, then the opaque draw it covered */
    u32 stacked = tok[1] < SCRUB_STACK ? tok[1] : SCRUB_STACK;
    for (u32 i = 0; i <= stacked + 1u; i++) {
        int under = i > stacked, dup = 0;
        u32 token = under ? tok[AT_PREV] : i ? tok[AT_STACK + i - 1u] : tok[0], id = token & 0x7fffu;
        u32 depth_at = AT_DEPTH + (under ? SP_DEPTHS - 1u : i);
        if (!id || id > g_sp.ndraw) continue;
        for (u32 j = 0; j < out->count; j++) dup |= out->layer[j].draw_id == id;
        if (dup) continue;
        ScrubHitLayer hit = {id, token >> 24, (token >> 16) & 255u, g_sp.info[id - 1].pass_type, 0.0f, under};
        memcpy(&hit.z, &tok[depth_at], sizeof hit.z);
        u32 at = out->count++, key = layer_key(&hit);
        while (at && layer_key(&out->layer[at - 1]) < key) out->layer[at] = out->layer[at - 1], at--;
        out->layer[at] = hit;
    }
    return out->count != 0;
}

int scrub_pick_select(int fx, int fy, int layer, int toggle)
{
    ScrubHitStack st;
    if (!scrub_pick_probe(fx, fy, &st)) return 0;
    if (layer < 0 || layer >= (int)st.count) layer = (int)st.count - 1;
    u32 id = st.layer[layer].draw_id;
    for (u32 i = 0; i < g_sp.nsel; i++)
        if (g_sp.sel[i].id == id) {
            if (!toggle) return 1;
            memmove(&g_sp.sel[i], &g_sp.sel[i + 1], (g_sp.nsel - i - 1) * sizeof g_sp.sel[0]);
            g_sp.nsel--;
            return 1;
        }
    if (!toggle) g_sp.nsel = 0;
    if (g_sp.nsel == g_sp.sel_cap) {
        u32 cap = g_sp.sel_cap ? 2 * g_sp.sel_cap : 16;
        if (cap > g_sp.ndraw) cap = g_sp.ndraw; /* one entry per distinct draw in this frame */
        ScrubSel *sel = realloc(g_sp.sel, cap * sizeof *sel);
        if (!sel) return 0;
        g_sp.sel = sel;
        g_sp.sel_cap = cap;
    }
    g_sp.sel[g_sp.nsel++] = (ScrubSel){id, fx, fy, layer, st};
    return 1;
}

void scrub_pick_select_clear(void) { g_sp.nsel = 0; }
u32 scrub_pick_selected_count(void) { return g_sp.nsel; }

/* Matches cbuffer OV. Bit zero stays clear for pixels with no draw. */
typedef struct OverlayCB {
    f32 view[4];
    u32 dims[4], sel_bits[SCRUB_MAX_DRAWS / 32];
} OverlayCB;

static int overlay_ready(void)
{
    D3D11_TEXTURE2D_DESC d = {0};
    D3D11_RASTERIZER_DESC r = {D3D11_FILL_SOLID, D3D11_CULL_NONE};
    D3D11_BUFFER_DESC b = {sizeof(OverlayCB), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    if (g_sp.ov_ps && g_sp.ov_w == g_gfx.frame_w && g_sp.ov_h == g_gfx.frame_h) return 1;
    scrub_pick_release_view();
    d.Width = g_sp.ov_w = g_gfx.frame_w, d.Height = g_sp.ov_h = g_gfx.frame_h, d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM, d.Usage = D3D11_USAGE_DEFAULT, d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    r.DepthClipEnable = TRUE;
    return SUCCEEDED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &g_sp.ov_tex)) &&
           SUCCEEDED(ID3D11Device_CreateRenderTargetView(g_gfx.dev, (ID3D11Resource *)g_sp.ov_tex, NULL, &g_sp.ov_rtv)) &&
           SUCCEEDED(ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)g_sp.ov_tex, NULL, &g_sp.ov_srv)) &&
           SUCCEEDED(ID3D11Device_CreateRasterizerState(g_gfx.dev, &r, &g_rs)) &&
           SUCCEEDED(ID3D11Device_CreateBuffer(g_gfx.dev, &b, NULL, &g_sp.ov_cb)) &&
           gfx_shaders(scrub_pick_hlsl_overlay, "scrub_overlay", &g_sp.ov_vs, &g_sp.ov_ps);
}

/* The frame with the hovered and selected silhouettes (mode 0) or the draw-id map (mode 1), drawn into a texture the
 * Scrubber shows. The context's other state is put back as it was. */
ID3D11ShaderResourceView *scrub_pick_overlay(int mode)
{
    ID3D11DeviceContext *c = g_gfx.ctx;
    ID3D11RenderTargetView *rtv[1] = {NULL};
    ID3D11DepthStencilView *dsv = NULL;
    ID3D11VertexShader *vs = NULL;
    ID3D11PixelShader *ps = NULL;
    ID3D11InputLayout *layout = NULL;
    ID3D11BlendState *blend = NULL;
    ID3D11DepthStencilState *dss = NULL;
    ID3D11RasterizerState *rs = NULL;
    ID3D11ShaderResourceView *old[5] = {0};
    ID3D11Buffer *old_cb = NULL;
    D3D11_VIEWPORT vp, old_vp;
    D3D_PRIMITIVE_TOPOLOGY topo;
    FLOAT factor[4];
    UINT nvp = 1, ref, mask;
    OverlayCB cb = {{(f32)g_sp.vx, (f32)g_sp.vy, (f32)g_sp.vw, (f32)g_sp.vh},
                    {g_sp.cw, g_sp.ch, (u32)mode | ((u32)g_sp.near_high << 8), g_sp.hover}, {0}};
    ID3D11ShaderResourceView *views[5];
    if (!g_sp.have || !overlay_ready()) return NULL;
    for (u32 i = 0; i < g_sp.nsel; i++) {
        u32 id = g_sp.sel[i].id;
        cb.sel_bits[id >> 5] |= 1u << (id & 31u);
    }
    views[0] = g_sp.snap.srv, views[1] = g_sp.srv[0], views[2] = g_sp.srv[1], views[3] = g_sp.srv[2];
    views[4] = g_sp.srv[SP_PREV];
    vp = (D3D11_VIEWPORT){0, 0, (f32)g_sp.ov_w, (f32)g_sp.ov_h, 0, 1};
    gfx_lock();
    ID3D11DeviceContext_OMGetRenderTargets(c, 1, rtv, &dsv);
    ID3D11DeviceContext_VSGetShader(c, &vs, NULL, NULL);
    ID3D11DeviceContext_PSGetShader(c, &ps, NULL, NULL);
    ID3D11DeviceContext_IAGetInputLayout(c, &layout);
    ID3D11DeviceContext_IAGetPrimitiveTopology(c, &topo);
    ID3D11DeviceContext_OMGetBlendState(c, &blend, factor, &mask);
    ID3D11DeviceContext_OMGetDepthStencilState(c, &dss, &ref);
    ID3D11DeviceContext_RSGetState(c, &rs);
    ID3D11DeviceContext_RSGetViewports(c, &nvp, &old_vp);
    ID3D11DeviceContext_PSGetShaderResources(c, 0, _countof(old), old);
    ID3D11DeviceContext_PSGetConstantBuffers(c, 0, 1, &old_cb);
    ID3D11DeviceContext_UpdateSubresource(c, (ID3D11Resource *)g_sp.ov_cb, 0, NULL, &cb, 0, 0);
    ID3D11DeviceContext_OMSetRenderTargets(c, 1, &g_sp.ov_rtv, NULL);
    ID3D11DeviceContext_OMSetBlendState(c, NULL, NULL, 0xffffffffu);
    ID3D11DeviceContext_OMSetDepthStencilState(c, NULL, 0);
    ID3D11DeviceContext_RSSetState(c, g_rs);
    ID3D11DeviceContext_RSSetViewports(c, 1, &vp);
    ID3D11DeviceContext_IASetInputLayout(c, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(c, g_sp.ov_vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(c, g_sp.ov_ps, NULL, 0);
    ID3D11DeviceContext_PSSetConstantBuffers(c, 0, 1, &g_sp.ov_cb);
    ID3D11DeviceContext_PSSetShaderResources(c, 0, _countof(views), views);
    ID3D11DeviceContext_Draw(c, 3, 0);
    ID3D11DeviceContext_PSSetShaderResources(c, 0, _countof(old), old);
    ID3D11DeviceContext_PSSetConstantBuffers(c, 0, 1, &old_cb);
    ID3D11DeviceContext_RSSetViewports(c, nvp, &old_vp);
    ID3D11DeviceContext_RSSetState(c, rs);
    ID3D11DeviceContext_OMSetDepthStencilState(c, dss, ref);
    ID3D11DeviceContext_OMSetBlendState(c, blend, factor, mask);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, topo);
    ID3D11DeviceContext_IASetInputLayout(c, layout);
    ID3D11DeviceContext_PSSetShader(c, ps, NULL, 0);
    ID3D11DeviceContext_VSSetShader(c, vs, NULL, 0);
    ID3D11DeviceContext_OMSetRenderTargets(c, 1, rtv, dsv);
    gfx_unlock();
    SP_RELEASE(rtv[0]), SP_RELEASE(dsv), SP_RELEASE(vs), SP_RELEASE(ps), SP_RELEASE(layout), SP_RELEASE(blend), SP_RELEASE(dss), SP_RELEASE(rs);
    SP_RELEASE(old_cb);
    for (u32 i = 0; i < _countof(old); i++) SP_RELEASE(old[i]);
    return g_sp.ov_srv;
}

/* A texture's pixels to a BMP, through a staging copy. */
static int write_texture(const char *path, ID3D11Texture2D *src, u32 w, u32 h)
{
    ID3D11DeviceContext *c = g_gfx.ctx;
    D3D11_TEXTURE2D_DESC d;
    D3D11_MAPPED_SUBRESOURCE m;
    ID3D11Texture2D *stage = NULL;
    u32 *px = NULL;
    int ok = 0;
    ID3D11Texture2D_GetDesc(src, &d);
    d.Usage = D3D11_USAGE_STAGING, d.BindFlags = d.MiscFlags = 0, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    gfx_lock();
    if (SUCCEEDED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &stage))) {
        ID3D11DeviceContext_CopyResource(c, (ID3D11Resource *)stage, (ID3D11Resource *)src);
        if (SUCCEEDED(ID3D11DeviceContext_Map(c, (ID3D11Resource *)stage, 0, D3D11_MAP_READ, 0, &m))) {
            px = malloc((size_t)w * h * 4);
            if (px) {
                for (u32 y = 0; y < h; y++) memcpy(px + (size_t)y * w, (const u8 *)m.pData + (size_t)y * m.RowPitch, (size_t)w * 4);
                ok = 1;
            }
            ID3D11DeviceContext_Unmap(c, (ID3D11Resource *)stage, 0);
        }
        ID3D11Texture2D_Release(stage);
    }
    gfx_unlock();
    ok = ok && frame_write_bmp(path, px, w, h);
    free(px);
    return ok;
}

int scrub_pick_write_bmp(const char *path, int mode)
{
    if (!g_sp.have) return 0;
    if (mode < 0) return write_texture(path, g_sp.snap.tex, g_sp.snap.w, g_sp.snap.h);
    return scrub_pick_overlay(mode) && write_texture(path, g_sp.ov_tex, g_sp.ov_w, g_sp.ov_h);
}

/* --scrub-at V[:AGE] and --scrub-pick-at X,Y[:LAYER|all] (headless: the picks the person would make with the mouse) */
int scrub_pick_option(const char *arg, const char *value)
{
    if (!strcmp(arg, "--scrub-at")) {
        const char *colon = strchr(value, ':');
        g_shot_vb = (int)strtoul(value, NULL, 10);
        g_shot_age = colon ? atoi(colon + 1) : -1;
        return 0; /* rewind.c reads the vertical blank */
    }
    if (strcmp(arg, "--scrub-pick-at")) return 0;
    const char *colon = strchr(value, ':');
    g_pick_x = atoi(value);
    g_pick_y = strchr(value, ',') ? atoi(strchr(value, ',') + 1) : 0;
    g_pick_layer = !colon ? 0 : !strcmp(colon + 1, "all") ? -2 : atoi(colon + 1);
    g_want_pick = g_pick_given = 1;
    return 1;
}

int scrub_pick_shot_age(void) { return g_shot_age; }
int scrub_pick_headless_wanted(void) { return g_pick_given; }

void scrub_pick_poll(u32 vblank)
{
    if (g_shot_vb && !g_shot_armed && vblank + 1u >= (u32)g_shot_vb) g_scrub_arm_next = g_shot_armed = 1;
}

int scrub_pick_hold(void)
{
    static int s_wait;
    if (g_sp.have || g_sp.failed || g_scrub_replaying) return 0;
    if (g_shot_vb && !g_shot_armed) return ++s_wait <= 4000; /* a headless --scrub-at is still ahead: keep the newest frame coming */
    if (!g_sp.ever) return 0;
    if (!g_sp.armed && !g_scrub_arm_next && !g_shot_armed) g_scrub_arm_next = 1;
    return ++g_sp.hold <= 8;
}

void scrub_pick_headless_select(void)
{
    ScrubHitStack st;
    if (!g_want_pick || !g_sp.have) return;
    g_want_pick = 0;
    if (!scrub_pick_probe(g_pick_x, g_pick_y, &st)) {
        port_log("scrub: no draw at (%d,%d)\n", g_pick_x, g_pick_y);
        return;
    }
    int first = g_pick_layer == -2 ? (int)st.count - 1 : g_pick_layer, last = g_pick_layer == -2 ? 0 : first;
    if (first >= (int)st.count) first = last = (int)st.count - 1;
    for (int i = first; i >= last; i--) {
        scrub_pick_select(g_pick_x, g_pick_y, i, 1);
        port_log("scrub: picked draw %u (%s) layer %d of %u at (%d,%d)\n", st.layer[i].draw_id, scrub_pass_name(st.layer[i].pass_type), i,
                 st.count, g_pick_x, g_pick_y);
    }
}
