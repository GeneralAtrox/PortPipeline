/* A kept scene drawn at any moment between it and the one before (gc_gx_interp.h).
 *
 * The whole scene goes into one Direct3D command list, made on a deferred context: its clears, draws and EFB copies in
 * order onto a second display target, then the copy to the frame. Vertices, movements and TEV constants are buffers made
 * once with it. The vertex shader adds each vertex's movement times (1 - alpha), so a new moment is one small constant
 * and one ExecuteCommandList, and at alpha 1 the vertices are the scene's own bits. Making the list needs neither the
 * device context nor its lock.
 *
 * A draw that samples an EFB copy made in this scene samples the in-between picture's own copy instead; copies from
 * earlier scenes are the game's (gc_gx_display.c gives a copy a new surface while a kept scene holds its last one).
 *
 * Calls that present.h counts go straight to the interface here: its counters belong to the immediate context's user.
 *
 * Nearest existing: gc_gx_pass.c replays the same packets on the immediate context, once, with the vertices as they are. */
#include <windows.h>
#include <string.h>
#include "gc_gx_interp.h"
#include "gc_gx_display.h"
#include <d3d11_1.h>
#include "base.h"

#ifndef GC_GPU_REPLAY
static ID3D11DeviceContext *s_def;
static ID3D11DeviceContext1 *s_def1;
static ID3D11VertexShader *s_vs;
static ID3D11InputLayout *s_layout;
static ID3D11Buffer *s_back; /* 1 - alpha */
static ID3D11CommandList *s_list;
static GxTwin s_twin;
static struct { ID3D11Texture2D *tex; ID3D11ShaderResourceView *srv; u32 w, h; } s_copy[GX_SCENE_COPIES];
static int s_native_lists;

/* While the list is made */
static const GxPacket *s_was; /* the draw before, if nothing else was bound since */
static ID3D11RenderTargetView *s_target;
static ID3D11ShaderResourceView *s_seen[8];
static ID3D11Buffer *s_buffer[4]; /* vertices, movements, TEV constants, the blit's constants */

static int make(void)
{
    static const D3D11_INPUT_ELEMENT_DESC moves[] = {
        {"TEXCOORD", 10, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 11, DXGI_FORMAT_R32G32B32_FLOAT, 1, 16, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 12, DXGI_FORMAT_R32G32B32_FLOAT, 1, 28, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 2, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 40, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 3, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 44, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    D3D11_INPUT_ELEMENT_DESC il[GX_VERTEX_ELEMENTS + _countof(moves)];
    D3D11_FEATURE_DATA_D3D11_OPTIONS o = {0};
    D3D11_FEATURE_DATA_THREADING t = {0};
    D3D11_BUFFER_DESC d = {0};
    ID3D11Device *dev = g_gfx.dev;
    if (FAILED(ID3D11Device_CheckFeatureSupport(dev, D3D11_FEATURE_D3D11_OPTIONS, &o, sizeof o)) || !o.ConstantBufferOffsetting) return 0;
    if (SUCCEEDED(ID3D11Device_CheckFeatureSupport(dev, D3D11_FEATURE_THREADING, &t, sizeof t))) s_native_lists = t.DriverCommandLists != 0;
    if (FAILED(ID3D11Device_CreateDeferredContext(dev, 0, &s_def)) ||
        FAILED(ID3D11DeviceContext_QueryInterface(s_def, &IID_ID3D11DeviceContext1, (void **)&s_def1))) return 0;
    d.ByteWidth = 16, d.Usage = D3D11_USAGE_DEFAULT, d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(dev->lpVtbl->CreateBuffer(dev, &d, NULL, &s_back))) return 0;
    memcpy(il, gx_vertex_elements, GX_VERTEX_ELEMENTS * sizeof *il);
    memcpy(il + GX_VERTEX_ELEMENTS, moves, sizeof moves);
    ID3D10Blob *code = gx_compile_tev("vs_lerp", "vs_5_0");
    if (!code) return 0;
    const void *bytes = ID3D10Blob_GetBufferPointer(code);
    SIZE_T size = ID3D10Blob_GetBufferSize(code);
    int ok = SUCCEEDED(ID3D11Device_CreateVertexShader(dev, bytes, size, NULL, &s_vs)) &&
             SUCCEEDED(ID3D11Device_CreateInputLayout(dev, il, _countof(il), bytes, size, &s_layout));
    ID3D10Blob_Release(code);
    return ok;
}

int gx_blend_ready(void)
{
    static int made; /* 1, or -1: it cannot be */
    if (!made) {
        made = make() ? 1 : -1;
        if (made < 0) port_log("gx: this device cannot draw in-between frames; each tick's own are shown\n");
        else port_log("gx: in-between frames from the last two scenes, command lists by the %s\n", s_native_lists ? "driver" : "runtime");
    }
    if (made < 0) return 0;
    if (s_twin.rt || gx_display_twin(&s_twin)) return 1;
    port_log("gx: no memory for an in-between display picture\n");
    return 0;
}

void gx_blend_aim(GxScene *s)
{
    gfx_screen_rect(g_gfx.draw_w, g_gfx.draw_h, gx_proj_hook ? 1.0f : g_gfx.wide_k, g_gfx.tall_k, s->rect); /* as gx_efb_copy's */
    if (s->rt) ID3D11RenderTargetView_Release(s->rt);
    s->rt = g_gfx.draw_rtv;
    if (s->rt) ID3D11RenderTargetView_AddRef(s->rt);
}

static ID3D11Buffer *fixed(const void *data, size_t bytes, UINT bind)
{
    D3D11_BUFFER_DESC d = {0};
    D3D11_SUBRESOURCE_DATA sd = {0};
    ID3D11Buffer *b = NULL;
    d.ByteWidth = (UINT)bytes, d.Usage = D3D11_USAGE_IMMUTABLE, d.BindFlags = bind;
    sd.pSysMem = data;
    return SUCCEEDED(g_gfx.dev->lpVtbl->CreateBuffer(g_gfx.dev, &d, &sd, &b)) ? b : NULL;
}

/* A triangle over the viewport through the blit's shaders: a clear (white, scaled by the blend factor), or the frame */
static void cover(const D3D11_VIEWPORT *vp, ID3D11ShaderResourceView *source)
{
    ID3D11DeviceContext_IASetInputLayout(s_def, NULL);
    ID3D11DeviceContext_VSSetShader(s_def, g_gxd.blit_vs, NULL, 0);
    ID3D11DeviceContext_VSSetConstantBuffers(s_def, 0, 1, &s_buffer[3]);
    ID3D11DeviceContext_PSSetShader(s_def, g_gxd.blit_ps, NULL, 0);
    ID3D11DeviceContext_PSSetConstantBuffers(s_def, 0, 1, &s_buffer[3]);
    ID3D11DeviceContext_PSSetShaderResources(s_def, 0, 1, &source);
    ID3D11DeviceContext_PSSetSamplers(s_def, 0, 1, &g_gxd.blit_samp);
    ID3D11DeviceContext_RSSetState(s_def, NULL);
    ID3D11DeviceContext_RSSetViewports(s_def, 1, vp);
    s_def->lpVtbl->Draw(s_def, 3, 0);
    s_was = NULL;
}

static void clear(const GxPacket *p)
{
    ID3D11DeviceContext_OMSetRenderTargets(s_def, 1, &s_twin.rt, s_twin.depth);
    ID3D11DeviceContext_OMSetBlendState(s_def, p->state.blend, p->state.factor, 0xFFFFFFFFu);
    ID3D11DeviceContext_OMSetDepthStencilState(s_def, p->state.depth, 0);
    s_target = s_twin.rt;
    cover(&p->view, g_gxd.white);
}

static void resolve(void)
{
    if (s_twin.resolve) ID3D11DeviceContext_ResolveSubresource(s_def, (ID3D11Resource *)s_twin.resolve, 0, (ID3D11Resource *)s_twin.color, 0,
                                                              DXGI_FORMAT_R8G8B8A8_UNORM);
}

static void drop_copy(u32 n)
{
    if (s_copy[n].srv) ID3D11ShaderResourceView_Release(s_copy[n].srv);
    if (s_copy[n].tex) ID3D11Texture2D_Release(s_copy[n].tex);
    s_copy[n].srv = NULL, s_copy[n].tex = NULL;
}

static int copy(u32 n, const D3D11_BOX *box)
{
    ID3D11Device *dev = g_gfx.dev;
    u32 w = box->right - box->left, h = box->bottom - box->top;
    if (s_copy[n].w != w || s_copy[n].h != h) drop_copy(n);
    if (!s_copy[n].tex) {
        D3D11_TEXTURE2D_DESC d = {0};
        d.Width = w, d.Height = h, d.MipLevels = d.ArraySize = 1, d.SampleDesc.Count = 1, d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.Usage = D3D11_USAGE_DEFAULT, d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev->lpVtbl->CreateTexture2D(dev, &d, NULL, &s_copy[n].tex))) s_copy[n].tex = NULL;
        else if (FAILED(ID3D11Device_CreateShaderResourceView(dev, (ID3D11Resource *)s_copy[n].tex, NULL, &s_copy[n].srv))) s_copy[n].srv = NULL;
        if (!s_copy[n].srv) {
            drop_copy(n);
            return 0;
        }
        s_copy[n].w = w, s_copy[n].h = h;
    }
    resolve();
    s_def->lpVtbl->CopySubresourceRegion(s_def, (ID3D11Resource *)s_copy[n].tex, 0, 0, 0, 0,
                                         (ID3D11Resource *)(s_twin.resolve ? s_twin.resolve : s_twin.color), 0, box);
    return 1;
}

static void scene_input(void)
{
    static const UINT stride[2] = {sizeof(GxVtx), sizeof(GxMove)}, offset[2] = {0, 0};
    ID3D11DeviceContext_IASetInputLayout(s_def, s_layout);
    ID3D11DeviceContext_IASetVertexBuffers(s_def, 0, 2, s_buffer, stride, offset);
    ID3D11DeviceContext_VSSetShader(s_def, s_vs, NULL, 0);
    ID3D11DeviceContext_VSSetConstantBuffers(s_def, 1, 1, &s_back);
}

static void constants(u32 set)
{
    ID3D11Buffer *none = NULL;
    UINT at = set * 32u, n = 32u; /* of 16 bytes */
    if (!s_native_lists) ID3D11DeviceContext_PSSetConstantBuffers(s_def, 0, 1, &none); /* the runtime's own lists miss a new offset otherwise */
    ID3D11DeviceContext1_PSSetConstantBuffers1(s_def1, 0, 1, &s_buffer[2], &at, &n);
}

/* made: this scene's copies so far, the views its draws know them by */
static void draw(const GxPacket *p, ID3D11ShaderResourceView *const *made, u32 copies)
{
    const GxPipeline *s = &p->state, *w = s_was ? &s_was->state : NULL;
    ID3D11RenderTargetView *target = p->logic ? s_twin.logic : s_twin.rt;
    ID3D11ShaderResourceView *views[8];
    if (!target) return;
    memcpy(views, s->srv, sizeof views);
    for (u32 i = 0; i < 8u; i++) {
        u32 k = p->mirrors >> i & 1 ? copies : 0;
        while (k && made[k - 1u] != views[i]) k--;
        if (k) views[i] = s_copy[k - 1u].srv;
    }
    if (!w) scene_input();
    if (target != s_target) ID3D11DeviceContext_OMSetRenderTargets(s_def, 1, &target, s_twin.depth), s_target = target;
    if (!w || s->blend != w->blend || memcmp(s->factor, w->factor, sizeof s->factor))
        ID3D11DeviceContext_OMSetBlendState(s_def, s->blend, s->factor, 0xFFFFFFFFu);
    if (!w || s->depth != w->depth) ID3D11DeviceContext_OMSetDepthStencilState(s_def, s->depth, 0);
    if (!w || s->raster != w->raster) ID3D11DeviceContext_RSSetState(s_def, s->raster);
    if (!w || s->ps != w->ps) ID3D11DeviceContext_PSSetShader(s_def, s->ps, NULL, 0);
    if (!w || memcmp(s->smp, w->smp, sizeof s->smp)) ID3D11DeviceContext_PSSetSamplers(s_def, 0, 8, s->smp);
    if (!w || memcmp(views, s_seen, sizeof views)) {
        ID3D11DeviceContext_PSSetShaderResources(s_def, 0, 8, views);
        memcpy(s_seen, views, sizeof s_seen);
    }
    if (!w || memcmp(&p->view, &s_was->view, sizeof p->view)) ID3D11DeviceContext_RSSetViewports(s_def, 1, &p->view);
    if (!w || memcmp(&p->box, &s_was->box, sizeof p->box)) ID3D11DeviceContext_RSSetScissorRects(s_def, 1, &p->box);
    if (!w || p->words != s_was->words) constants(p->words);
    s_def->lpVtbl->Draw(s_def, p->count, p->first);
    s_was = p;
}

static void frame(const GxScene *s)
{
    static const float black[4] = {0, 0, 0, 1};
    D3D11_VIEWPORT vp = {0};
    vp.TopLeftX = (f32)s->rect[0], vp.TopLeftY = (f32)s->rect[1], vp.Width = (f32)s->rect[2], vp.Height = (f32)s->rect[3], vp.MaxDepth = 1;
    resolve();
    ID3D11DeviceContext_OMSetRenderTargets(s_def, 1, &s->rt, NULL);
    ID3D11DeviceContext_ClearRenderTargetView(s_def, s->rt, black);
    ID3D11DeviceContext_OMSetBlendState(s_def, NULL, NULL, 0xFFFFFFFFu);
    ID3D11DeviceContext_OMSetDepthStencilState(s_def, NULL, 0);
    cover(&vp, s_twin.srv);
}

static int buffers(const GxScene *s)
{
    struct { f32 rect[4]; u32 copy[4]; } blit = {0};
    blit.rect[0] = (f32)s->x / GX_EFB_W, blit.rect[1] = (f32)s->y / GX_EFB_H;
    blit.rect[2] = (f32)s->w / GX_EFB_W, blit.rect[3] = (f32)s->h / GX_EFB_H;
    s_buffer[0] = fixed(s->vtx, (size_t)s->count * sizeof *s->vtx, D3D11_BIND_VERTEX_BUFFER);
    s_buffer[1] = fixed(s->move, (size_t)s->count * sizeof *s->move, D3D11_BIND_VERTEX_BUFFER);
    s_buffer[2] = fixed(s->set, (size_t)s->sets * sizeof *s->set, D3D11_BIND_CONSTANT_BUFFER);
    s_buffer[3] = fixed(&blit, sizeof blit, D3D11_BIND_CONSTANT_BUFFER);
    return s_buffer[0] && s_buffer[1] && s_buffer[2] && s_buffer[3];
}

int gx_blend_build(const GxScene *s)
{
    static const float black[4] = {0};
    ID3D11ShaderResourceView *made[GX_SCENE_COPIES] = {0};
    u32 copies = 0;
    if (s_list) ID3D11CommandList_Release(s_list);
    s_list = NULL;
    if (!s->count || !s->sets || !s->rt || !s_twin.rt) return 0;
    int ok = buffers(s);
    s_was = NULL, s_target = NULL;
    if (ok) {
        ID3D11DeviceContext_ClearRenderTargetView(s_def, s_twin.rt, black);
        ID3D11DeviceContext_ClearDepthStencilView(s_def, s_twin.depth, D3D11_CLEAR_DEPTH, 1, 0);
        ID3D11DeviceContext_IASetPrimitiveTopology(s_def, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    }
    for (u32 i = 0; ok && i < s->ops; i++) {
        const GxOp *o = &s->op[i];
        if (o->kind == GX_OP_DRAW) draw(&o->p, made, copies);
        else if (o->kind == GX_OP_CLEAR) clear(&o->p);
        else {
            ok = copy(copies, &o->box);
            made[copies++] = o->p.state.srv[0];
        }
    }
    if (ok) frame(s);
    if (FAILED(ID3D11DeviceContext_FinishCommandList(s_def, FALSE, &s_list))) s_list = NULL;
    if (!ok && s_list) ID3D11CommandList_Release(s_list), s_list = NULL;
    for (u32 i = 0; i < 4u; i++) { /* the list keeps its own references */
        if (s_buffer[i]) ID3D11Buffer_Release(s_buffer[i]);
        s_buffer[i] = NULL;
    }
    return s_list != NULL;
}

void gx_blend_draw(f32 alpha)
{
    f32 back[4] = {0};
    if (!s_list) return;
    back[0] = 1.0f - alpha;
    ID3D11DeviceContext_UpdateSubresource(g_gfx.ctx, (ID3D11Resource *)s_back, 0, NULL, back, 0, 0);
    ID3D11DeviceContext_ExecuteCommandList(g_gfx.ctx, s_list, TRUE);
    gfx_resolve();
}

void gx_blend_drop(void)
{
    if (s_list) ID3D11CommandList_Release(s_list);
    s_list = NULL;
    for (u32 i = 0; i < GX_SCENE_COPIES; i++) drop_copy(i);
    gx_display_twin_drop(&s_twin);
}
#endif
