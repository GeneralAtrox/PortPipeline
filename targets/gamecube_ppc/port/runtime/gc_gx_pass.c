/* The pending display draws (gc_gx_pass.h) and their replay onto the display targets.
 *
 * What a pending draw samples must still be there when it is drawn. It holds a reference on each texture, so
 * gc_gx_texstore.c gives changed bytes a new surface, and an EFB copy (which writes its texture in place) flushes first.
 * The TEV constants of the whole pass go up in one buffer, bound by offset; without Direct3D 11.1's offsets, one map a set.
 *
 * Nearest existing: gc_gx_submit.c (the native EFB's draws, and the vertex ring both use). */
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "gc_gx_pass.h"
#include <d3d11_1.h>
#include "base.h"

#define PACKETS 2048u
#define SETS 1024u
#define SPARE 8u              /* packets and sets one GX draw can still add after gx_pass_full said no */
#define PASS_VERTICES 32768u
#define ROOM (GX_RING_BYTES / (u32)sizeof(GxVtx)) /* one draw can be as long as the ring; pages are touched as used */
#define SET_BYTES 512u        /* offsets come in 256-byte steps */

static GxPacket s_packet[PACKETS];
static u32 s_packets, s_set[SETS][GX_TEV_CB_WORDS], s_sets, s_serial, s_count;
static GxVtx *s_vtx, *s_mid;
static int s_has_mid;
static ID3D11Buffer *s_cb;
static ID3D11DeviceContext1 *s_ctx1; /* set if constants can be bound by offset */
static u64 s_passes, s_drawn;

int gx_pass_full(void) { return s_packets + SPARE > PACKETS || s_sets + SPARE > SETS || s_count > PASS_VERTICES; }
int gx_pass_pending(void) { return s_packets != 0; }

static GxVtx *room(GxVtx **at)
{
    if (!*at && (*at = (GxVtx *)malloc((size_t)ROOM * sizeof **at)) == NULL) gc_stop("host_memory", "no memory for the display pass", ROOM);
    return *at;
}

void gx_pass_add(const GxPacket *p, const u32 *words, u32 serial, const GxVtx *v, const GxVtx *between)
{
    GxPacket *k = &s_packet[s_packets];
    if (s_packets == PACKETS || s_count + p->count > ROOM) gc_stop("gx_pass", "a display draw was added to a full pass", s_packets);
    if (!s_sets || serial != s_serial) {
        if (s_sets == SETS) gc_stop("gx_pass", "a display draw was added to a full pass", s_sets);
        memcpy(s_set[s_sets++], words, sizeof s_set[0]);
        s_serial = serial;
    }
    *k = *p;
    k->first = s_count, k->words = s_sets - 1u;
    for (u32 i = 0; i < 8; i++)
        if (k->state.srv[i]) ID3D11ShaderResourceView_AddRef(k->state.srv[i]);
    memcpy(room(&s_vtx) + s_count, v, p->count * sizeof *v);
    if (between) {
        memcpy(room(&s_mid) + s_count, between, p->count * sizeof *v);
        s_has_mid = 1;
    }
    s_count += p->count;
    s_packets++;
}

void gx_pass_drop(void)
{
    for (u32 p = 0; p < s_packets; p++)
        for (u32 i = 0; i < 8; i++)
            if (s_packet[p].state.srv[i]) ID3D11ShaderResourceView_Release(s_packet[p].state.srv[i]);
    s_packets = s_sets = s_count = 0;
    s_has_mid = 0;
}

static int buffers(void)
{
    D3D11_FEATURE_DATA_D3D11_OPTIONS o = {0};
    D3D11_BUFFER_DESC d = {0};
    if (s_cb) return 1;
    d.Usage = D3D11_USAGE_DYNAMIC, d.BindFlags = D3D11_BIND_CONSTANT_BUFFER, d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (SUCCEEDED(ID3D11Device_CheckFeatureSupport(g_gfx.dev, D3D11_FEATURE_D3D11_OPTIONS, &o, sizeof o)) && o.ConstantBufferOffsetting &&
        SUCCEEDED(ID3D11DeviceContext_QueryInterface(g_gfx.ctx, &IID_ID3D11DeviceContext1, (void **)&s_ctx1))) {
        d.ByteWidth = SETS * SET_BYTES;
        if (SUCCEEDED(ID3D11Device_CreateBuffer(g_gfx.dev, &d, NULL, &s_cb))) return 1;
        ID3D11DeviceContext1_Release(s_ctx1);
        s_ctx1 = NULL;
    }
    d.ByteWidth = SET_BYTES;
    return SUCCEEDED(ID3D11Device_CreateBuffer(g_gfx.dev, &d, NULL, &s_cb));
}

/* Sets first .. first + n - 1 to the start of the buffer */
static void upload_sets(u32 first, u32 n)
{
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ID3D11DeviceContext_Map(g_gfx.ctx, (ID3D11Resource *)s_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    for (u32 i = 0; i < n; i++) memcpy((u8 *)m.pData + (size_t)i * SET_BYTES, s_set[first + i], sizeof s_set[0]);
    ID3D11DeviceContext_Unmap(g_gfx.ctx, (ID3D11Resource *)s_cb, 0);
}

static void bind_set(u32 set)
{
    if (s_ctx1) {
        UINT at = set * (SET_BYTES / 16u), n = SET_BYTES / 16u;
        ID3D11DeviceContext1_PSSetConstantBuffers1(s_ctx1, 0, 1, &s_cb, &at, &n);
    } else upload_sets(set, 1);
}

static void replay(const GxVtx *vertices, int between)
{
    ID3D11DeviceContext *c = g_gfx.ctx;
    ID3D11RenderTargetView *bound = NULL;
    ID3D11ShaderResourceView *seen[8] = {0}, *views[8];
    const GxPacket *was = NULL;
    GxVtx *dst = gx_submit_map(s_count);
    if (!dst) return;
    memcpy(dst, vertices, s_count * sizeof *dst);
    gx_submit_unmap();
    u32 base = gx_submit_take(s_count);
    for (u32 i = 0; i < s_packets; i++) {
        const GxPacket *p = &s_packet[i];
        const GxPipeline *s = &p->state, *w = was ? &was->state : NULL;
        ID3D11DepthStencilView *depth;
        ID3D11RenderTargetView *target = gx_display_target(p->logic, between, &depth);
        if (!target) continue;
        memcpy(views, s->srv, sizeof views);
        if (between && p->mirrors) gx_between_views(p, views);
        if (target != bound) ID3D11DeviceContext_OMSetRenderTargets(c, 1, &target, depth), bound = target;
        if (!w || s->blend != w->blend || memcmp(s->factor, w->factor, sizeof s->factor))
            ID3D11DeviceContext_OMSetBlendState(c, s->blend, s->factor, 0xFFFFFFFFu);
        if (!w || s->depth != w->depth) ID3D11DeviceContext_OMSetDepthStencilState(c, s->depth, 0);
        if (!w || s->raster != w->raster) ID3D11DeviceContext_RSSetState(c, s->raster);
        if (!w || s->ps != w->ps) ID3D11DeviceContext_PSSetShader(c, s->ps, NULL, 0);
        if (!w || memcmp(s->smp, w->smp, sizeof s->smp)) ID3D11DeviceContext_PSSetSamplers(c, 0, 8, s->smp);
        if (!w || memcmp(views, seen, sizeof views)) ID3D11DeviceContext_PSSetShaderResources(c, 0, 8, views), memcpy(seen, views, sizeof seen);
        if (!w || memcmp(&p->view, &was->view, sizeof p->view)) ID3D11DeviceContext_RSSetViewports(c, 1, &p->view);
        if (!w || memcmp(&p->box, &was->box, sizeof p->box)) ID3D11DeviceContext_RSSetScissorRects(c, 1, &p->box);
        if (!w || p->words != was->words) bind_set(p->words);
        ID3D11DeviceContext_Draw(c, p->count, base + p->first);
        was = p;
        s_drawn++;
    }
}

void gx_pass_flush(void)
{
    if (!s_packets) return;
    if (buffers()) {
        gx_submit_input();
        if (s_ctx1) upload_sets(0, s_sets);
        else ID3D11DeviceContext_PSSetConstantBuffers(g_gfx.ctx, 0, 1, &s_cb);
        replay(s_vtx, 0);
        if (s_has_mid) replay(s_mid, 1);
        s_passes++;
    }
    gx_pass_drop();
}

void gx_pass_report(void)
{
    if (s_passes) port_log("gx display: %llu draws in %llu passes, constants bound by %s\n", (unsigned long long)s_drawn,
                           (unsigned long long)s_passes, s_ctx1 ? "offset" : "upload");
}
