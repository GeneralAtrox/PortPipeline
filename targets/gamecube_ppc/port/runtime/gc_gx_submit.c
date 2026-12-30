/* Track GX's immediate-context bindings and submit adjacent triangle lists with identical state in one draw.
 * Nearest existing: gc_gx_d3d.c decodes/transforms each guest draw and owns the D3D objects. */
#include <windows.h>
#include <string.h>
#include "gc_gx_display.h"
#include "gc_gx_pass.h"
#include "gc_gx_xf_gpu.h"
#include "base.h"

static ID3D11Buffer *s_vb, *s_cb;
static ID3D11InputLayout *s_layout;
static ID3D11VertexShader *s_vs;
static GxPipeline s_bound;
static ID3D11ShaderResourceView *s_display_maps[8];
static D3D11_VIEWPORT s_viewport;
static D3D11_RECT s_scissor;
static u32 s_words[GX_TEV_CB_WORDS];
static GxVtx s_batch[GX_BATCH_VERTICES], s_display[GX_BATCH_VERTICES];
static u32 s_count, s_ring_at, s_serial; /* s_serial: the bound words' (gx_tev_words) */
static u64 s_draws, s_uploads, s_queued;
int gx_submit_batch_enabled, gx_xf_pending;
static int s_bound_valid, s_view_valid, s_words_valid, s_input;

void gx_submit_init(ID3D11Buffer *vb, ID3D11Buffer *cb, ID3D11InputLayout *layout, ID3D11VertexShader *vs)
{
    char opt[2];
    gx_submit_batch_enabled = !(GetEnvironmentVariableA("GC_GX_BATCH", opt, sizeof opt) == 1 && opt[0] == '0');
    s_vb = vb;
    s_cb = cb;
    s_layout = layout;
    s_vs = vs;
}

GxVtx *gx_submit_map(u32 count)
{
    D3D11_MAPPED_SUBRESOURCE m;
    if (s_ring_at + count * sizeof(GxVtx) > GX_RING_BYTES) s_ring_at = 0;
    D3D11_MAP type = s_ring_at ? D3D11_MAP_WRITE_NO_OVERWRITE : D3D11_MAP_WRITE_DISCARD;
    if (FAILED(ID3D11DeviceContext_Map(g_gfx.ctx, (ID3D11Resource *)s_vb, 0, type, 0, &m))) return NULL;
    s_uploads++;
    return (GxVtx *)((u8 *)m.pData + s_ring_at);
}

void gx_submit_unmap(void)
{
    ID3D11DeviceContext_Unmap(g_gfx.ctx, (ID3D11Resource *)s_vb, 0);
}

u32 gx_submit_take(u32 count)
{
    u32 first = s_ring_at / (u32)sizeof(GxVtx);
    s_ring_at += count * (u32)sizeof(GxVtx);
    return first;
}

void gx_submit_stats(u64 *draws, u64 *uploads)
{
    /* Include the last GPU group in the frame counters. */
    if (gx_xf_pending) gx_submit_boundary();
    *draws = s_draws, *uploads = s_uploads;
}

void gx_submit_draw(u32 count)
{
    gx_submit_input(GX_INPUT_CPU);
    ID3D11DeviceContext_Draw(g_gfx.ctx, count, gx_submit_take(count));
    s_draws++;
}

/* A group of GPU XF draws into the native EFB. Its display draw waits in the display pass with the CPU's, instead of
 * leaving the native target and coming back for every group. */
void gx_submit_xf(u32 first, u32 n, u32 vertex, const D3D11_VIEWPORT *vp, const D3D11_RECT *sc)
{
    GxPacket p;
    gx_submit_input(GX_INPUT_XF);
    ID3D11DeviceContext_DrawIndexed(g_gfx.ctx, n, first, (INT)vertex);
    s_draws++, s_uploads++;
    if (!gx_display_rt || !gx_display_packet(&p, n, &s_bound, vp, sc)) return;
    p.xf = 1, p.first = first, p.vertex = vertex;
    gx_pass_add(&p, s_words, s_serial, NULL);
}

void gx_submit_input(int kind)
{
    ID3D11DeviceContext *c = g_gfx.ctx;
    UINT stride = sizeof(GxVtx), offset = 0;
    if (kind == s_input) return;
    s_input = kind;
    if (kind == GX_INPUT_NONE) return;
    ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
#if !defined(GC_GPU_REPLAY) || defined(GC_XF_TEST)
    if (kind != GX_INPUT_CPU) {
        gx_xf_input(kind == GX_INPUT_XF_DISPLAY);
        return;
    }
#endif
    ID3D11DeviceContext_IASetInputLayout(c, s_layout);
    ID3D11DeviceContext_IASetVertexBuffers(c, 0, 1, &s_vb, &stride, &offset);
    ID3D11DeviceContext_VSSetShader(c, s_vs, NULL, 0);
}

void gx_submit_display(const GxVtx *v, u32 n, const D3D11_VIEWPORT *vp, const D3D11_RECT *sc)
{
    gx_display_draw(v, n, &s_bound, s_words, s_serial, vp, sc);
    if (!gx_submit_batch_enabled) gx_submit_sync(); /* GC_GX_BATCH=0: every draw as it comes */
}

void gx_submit_flush(void)
{
#if !defined(GC_GPU_REPLAY) || defined(GC_XF_TEST)
    if (gx_xf_pending) gx_xf_flush();
#endif
    if (!s_count) return;
    GxVtx *dst = gx_submit_map(s_count);
    if (dst) {
        memcpy(dst, s_batch, s_count * sizeof *dst);
        gx_submit_unmap();
        gx_submit_draw(s_count);
        if (gx_display_rt) gx_display_draw(s_display, s_count, &s_bound, s_words, s_serial, &s_viewport, &s_scissor);
    } else {
        port_log("gx: batched vertex buffer map failed\n");
    }
    s_count = 0;
}

GxVtx *gx_submit_batch(u32 count)
{
    if (gx_xf_pending || s_count + count > GX_BATCH_VERTICES) gx_submit_flush();
    GxVtx *dst = s_batch + s_count;
    s_count += count;
    s_queued++;
    return dst;
}

void gx_display_batch(u32 n)
{
    gx_xf_display(s_display + s_count - n, s_batch + s_count - n, n);
}

void gx_submit_boundary(void)
{
    if (!gx_submit_batch_enabled) return;
    gfx_lock();
    gx_submit_flush();
    gfx_unlock();
}

/* What reads or changes the display EFB, or a texture its pending draws sample, comes here first. Those draws change
 * the bindings, so this is never called between comparing them and setting them. */
void gx_submit_sync(void)
{
    gx_submit_flush();
    if (!gx_pass_pending()) return;
    gx_pass_flush();
    s_bound_valid = s_view_valid = 0;
}

void gx_submit_invalidate(void)
{
    gx_submit_sync();
    s_bound_valid = s_view_valid = 0;
    /* A blit rebinds b0 and uses its own buffer. The TEV buffer's contents still hold. */
}

void gx_submit_bind(const GxPipeline *state, const u32 words[GX_TEV_CB_WORDS], u32 serial)
{
    ID3D11DeviceContext *c = g_gfx.ctx;
    if (gx_pass_full()) gx_submit_sync();
    int all = !gx_submit_batch_enabled || !s_bound_valid;
    int cb = !gx_submit_batch_enabled || !s_words_valid || serial != s_serial;
    int target = all || state->rt != s_bound.rt;
    int blend = all || state->blend != s_bound.blend || memcmp(state->factor, s_bound.factor, sizeof state->factor);
    int depth = all || state->depth != s_bound.depth;
    int raster = all || state->raster != s_bound.raster;
    int ps = all || state->ps != s_bound.ps;
    int textures = target || memcmp(state->srv, s_bound.srv, sizeof state->srv);
    /* A portrait and the next panel can share a guest atlas but use
     * different display textures. Flush before replacing the mirror. */
    int display = gx_display_rt && (textures || memcmp(gx_display_maps, s_display_maps, sizeof s_display_maps));
    int samplers = all || memcmp(state->smp, s_bound.smp, sizeof state->smp);
    if (!(cb || target || blend || depth || raster || ps || textures || display || samplers)) return;
    gx_submit_flush();
    if (cb) {
        D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(ID3D11DeviceContext_Map(c, (ID3D11Resource *)s_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            memcpy(m.pData, words, sizeof s_words);
            ID3D11DeviceContext_Unmap(c, (ID3D11Resource *)s_cb, 0);
            memcpy(s_words, words, sizeof s_words);
            s_serial = serial, s_words_valid = 1;
        }
    }
    if (target) ID3D11DeviceContext_OMSetRenderTargets(c, 1, &state->rt, g_gxd.dsv);
    if (blend) ID3D11DeviceContext_OMSetBlendState(c, state->blend, state->factor, 0xFFFFFFFFu);
    if (depth) ID3D11DeviceContext_OMSetDepthStencilState(c, state->depth, 0);
    if (raster) ID3D11DeviceContext_RSSetState(c, state->raster);
    if (all) gx_submit_input(GX_INPUT_NONE);
    if (ps) ID3D11DeviceContext_PSSetShader(c, state->ps, NULL, 0);
    if (all) ID3D11DeviceContext_PSSetConstantBuffers(c, 0, 1, &s_cb);
    if (textures) ID3D11DeviceContext_PSSetShaderResources(c, 0, 8, state->srv);
    if (display) {
        gx_display_bind(state->srv);
        memcpy(s_display_maps, gx_display_maps, sizeof s_display_maps);
    }
    if (samplers) ID3D11DeviceContext_PSSetSamplers(c, 0, 8, state->smp);
    s_bound = *state, s_bound_valid = gx_submit_batch_enabled;
}

void gx_submit_view(const D3D11_VIEWPORT *view, const D3D11_RECT *scissor)
{
    int all = !gx_submit_batch_enabled || !s_view_valid;
    int vp = all || memcmp(view, &s_viewport, sizeof *view);
    int sc = all || memcmp(scissor, &s_scissor, sizeof *scissor);
    if (!(vp || sc)) return;
    gx_submit_flush();
    if (vp) ID3D11DeviceContext_RSSetViewports(g_gfx.ctx, 1, view);
    if (sc) ID3D11DeviceContext_RSSetScissorRects(g_gfx.ctx, 1, scissor);
    if (gx_submit_batch_enabled) s_viewport = *view, s_scissor = *scissor, s_view_valid = 1;
}

void gx_submit_report(void)
{
    port_log("gx submission: %llu D3D draws, %llu vertex uploads, %llu GX draws queued for batching\n",
             (unsigned long long)s_draws, (unsigned long long)s_uploads, (unsigned long long)s_queued);
}
