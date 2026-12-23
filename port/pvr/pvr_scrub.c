/* The PowerVR's side of the Scrubber's draw-id picking (scrub_pick.h): while a frame is recorded, each batch is drawn a
 * second time right before its real draw, with pvr.hlsl's ps_pick (the batch's own shading and alpha test, no colour). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pvr_pipeline.h"
#include "scrub_pick.h"
#include "rewind_preview.h"
#include "perf.h"
#include <d3dcompiler.h> /* after gfx.h: the COM macros */

#define DEPTH_ALWAYS 7u
static ID3D11PixelShader *g_ps;

/* The pack keys of the frame being recorded: a key reads the whole texture, and one texture is on many batches. */
#define KEYS 256u
static struct { u32 tcw, w, h; u64 key; } g_key[KEYS];
static u32 g_keys;

static u32 fnv(u32 h, u32 v) { return (h ^ v) * 16777619u; }

static u64 pack_key(u32 tcw, u32 w, u32 h)
{
    u64 key;
    for (u32 i = 0; i < g_keys; i++)
        if (g_key[i].tcw == tcw && g_key[i].w == w && g_key[i].h == h) return g_key[i].key;
    key = pvr_pack_key(pvr_vram(), tcw, w, h, g_pvr_drawn->stride);
    if (g_keys < KEYS) g_key[g_keys].tcw = tcw, g_key[g_keys].w = w, g_key[g_keys].h = h, g_key[g_keys++].key = key;
    return key;
}

static void describe_texture(ScrubTexInfo *t, const PvrBatch *b)
{
    static const char *const fmt[8] = {"ARGB1555", "RGB565", "ARGB4444", "YUV422", "BUMP", "PAL4", "PAL8", "RESERVED"};
    static const char *const filter[4] = {"point", "bilinear", "trilinear_a", "trilinear_b"};
    const char *u = b->tsp & (1u << 16) ? "clamp" : b->tsp & (1u << 18) ? "mirror" : "wrap";
    const char *v = b->tsp & (1u << 15) ? "clamp" : b->tsp & (1u << 17) ? "mirror" : "wrap";
    u32 wide, rim, over;
    t->guest_addr = 0x05000000u + ((b->tcw & 0x1fffffu) << 3), t->w = 8u << ((b->tsp >> 3) & 7u), t->h = 8u << (b->tsp & 7u);
    t->fmt = (b->tcw >> 27) & 7u, t->hash = fnv(fnv(2166136261u, b->tcw), b->tsp & 0x3fu);
    t->mips = (b->tcw >> 31) && !(b->tcw & (1u << 26)) ? 4u + ((b->tsp >> 3) & 7u) : 1u;
    snprintf(t->fmt_name, sizeof t->fmt_name, "%s%s", fmt[t->fmt], (b->tcw >> 30) & 1u ? "_VQ" : "");
    snprintf(t->uv_smp, sizeof t->uv_smp, "%s/%s %s", u, v, filter[(b->tsp >> 13) & 3u]);
    t->key64 = pack_key(b->tcw, t->w, t->h);
    if (t->fmt == 5u || t->fmt == 6u) { /* its texels depend on palette RAM, which the key has no part of */
        snprintf(t->src_pack, sizeof t->src_pack, "ram, no packs (palettized)");
        return;
    }
    const char *status = pvr_pack_status(t->key64, &wide, &rim, &over);
    snprintf(t->src_pack, sizeof t->src_pack, "pack:%s%s%s%s", status, wide ? " wide" : "", rim ? " rim" : "", over ? " over" : "");
}

/* pvr.hlsl beside this source file, as the build's fxc read it, behind the pick prelude and with PICK_PASS. */
static int build_ps(void)
{
    typedef HRESULT (WINAPI *Compile)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO *, ID3DInclude *, LPCSTR, LPCSTR, UINT, UINT,
                                      ID3DBlob **, ID3DBlob **);
    char path[600], *name, *text;
    ID3DBlob *code = NULL, *err = NULL;
    HMODULE dll = LoadLibraryW(L"d3dcompiler_47.dll");
    Compile fn = dll ? (Compile)(void *)GetProcAddress(dll, "D3DCompile") : NULL;
    const char *prelude = scrub_pick_prelude();
    size_t pre = strlen(prelude), n;
    FILE *f;
    int ok = 0;
    strcpy_s(path, sizeof path - 16, __FILE__);
    name = strrchr(path, '\\');
    if (strrchr(path, '/') > name) name = strrchr(path, '/');
    strcpy_s(name ? name + 1 : path, 16, "pvr.hlsl");
    f = fn ? port_fopen(path, "rb") : NULL;
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    n = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    text = malloc(pre + n + 1);
    if (text && fread(text + pre, 1, n, f) == n) {
        memcpy(text, prelude, pre);
        text[pre + n] = 0;
        ok = SUCCEEDED(fn(text, pre + n, "pvr.hlsl", NULL, NULL, "ps_pick", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err)) &&
             SUCCEEDED(ID3D11Device_CreatePixelShader(g_gfx.dev, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), NULL, &g_ps));
        if (err) port_log("scrub: pvr ps_pick: %s\n", (const char *)ID3D10Blob_GetBufferPointer(err));
    }
    if (err) ID3D10Blob_Release(err);
    if (code) ID3D10Blob_Release(code);
    free(text);
    fclose(f);
    return ok;
}

/* Before a render's draws: records this one if the Scrubber asked. */
void pvr_scrub_begin(void)
{
    D3D11_TEXTURE2D_DESC d;
    if (!g_scrub_arm_next) {
        rewind_preview_unarmed();
        scrub_pick_begin_frame(0, 0); /* unarmed it only notes that this console picks: the window Scrubber holds for a frame */
        return;
    }
    ID3D11Texture2D_GetDesc(g_gfx.draw, &d);
    if (d.SampleDesc.Count > 1) return; /* a multisampled target keeps its thumbnails */
    g_keys = 0;
    g_scrub_near_high = 1; /* the PowerVR keeps 1/w: a larger depth is nearer */
    scrub_pick_begin_frame(g_gfx.draw_w, g_gfx.draw_h);
    if (g_scrub_pick_active && !g_ps && !build_ps()) scrub_pick_close();
}

/* After a render: the frame's native snapshot and statistics; the shader goes. */
void pvr_scrub_end(void)
{
    if (!g_scrub_pick_active) return;
    scrub_pick_end_frame();
    if (g_ps) ID3D11PixelShader_Release(g_ps);
    g_ps = NULL;
}

static void describe(ScrubDrawInfo *d, const PvrBatch *b, u32 list, int autosort)
{
    static const char *const cmp[8] = {"never", "less", "equal", "less_equal", "greater", "not_equal", "greater_equal", "always"};
    static const char *const fac[8] = {"zero", "one", "other_color", "inv_other_color", "src_alpha", "inv_src_alpha", "dst_alpha", "inv_dst_alpha"};
    static const char *const fog[4] = {"table", "vertex", "none", "table_alpha"};
    static const char *const cull[4] = {"none", "small", "negative", "positive"};
    u32 mode = pvr_depth_mode(list, b->isp, autosort), depth = g_perf_on ? g_perf_depth : 0;
    memset(d, 0, sizeof *d);
    d->pass_type = list == PVRX_LIST_TRANSLUCENT ? (mode == DEPTH_ALWAYS ? SCRUB_HUD : SCRUB_ALPHA) : SCRUB_OPAQUE;
    d->prim = 4; /* a triangle list */
    d->vtx_count = b->count, d->tri_count = b->count / 3u;
    d->shader_vs_hash = fnv(fnv(2166136261u, 0x50565256u), 1u);
    d->shader_ps_hash = fnv(fnv(2166136261u, b->flags & 7u), b->tsp & 0x0ff00000u);
    if (b->flags & PVR_BF_TEXTURE) describe_texture(&d->tex[d->tex_count++], b);
    if ((b->flags & PVR_BF_TEXTURE) && pvr_pack_wide(b->tcw, b->tsp) > 0.0f) snprintf(d->wide, sizeof d->wide, "wide pack image");
    snprintf(d->geo, sizeof d->geo, "%s", list == PVRX_LIST_TRANSLUCENT ? "translucent list" :
             b->flags & PVR_BF_PUNCH ? "punch-through list" : "opaque list");
    d->alpha_cut = list == PVRX_LIST_TRANSLUCENT && ((b->tsp >> 29) == 4u || ((b->tsp >> 26) & 7u) == 5u); /* blends by source alpha */
    if (list == PVRX_LIST_TRANSLUCENT) sprintf_s(d->blend, sizeof d->blend, "%s/%s%s", fac[b->tsp >> 29], fac[(b->tsp >> 26) & 7u], autosort ? " (autosort)" : "");
    else strcpy_s(d->blend, sizeof d->blend, "off");
    sprintf_s(d->depth, sizeof d->depth, "%s, write %s", cmp[mode & 7u], (b->isp >> 26) & 1u ? "off" : "on");
    strcpy_s(d->alpha_test, sizeof d->alpha_test, b->flags & PVR_BF_PUNCH ? "punch_through" : "off");
    strcpy_s(d->fog, sizeof d->fog, fog[(b->tsp >> 22) & 3u]);
    strcpy_s(d->cull, sizeof d->cull, cull[(b->isp >> 27) & 3u]);
    d->scissor[0] = b->clip[0], d->scissor[1] = b->clip[1], d->scissor[2] = b->clip[2] - b->clip[0], d->scissor[3] = b->clip[3] - b->clip[1];
    d->viewport[2] = d->guest_vp[2] = 640, d->viewport[3] = d->guest_vp[3] = 480;
    if (depth) { /* the game's call stack, when --perf-sample is keeping one */
        d->guest_pc = g_perf_stack[depth - 1 < PERF_DEPTH ? depth - 1 : PERF_DEPTH - 1];
        for (u32 i = 0; i < 8 && i < depth && i < PERF_DEPTH; i++) d->caller_stack[d->caller_n++] = g_perf_stack[depth - 1 - i];
    }
}

/* Right before the batch's real draw, state bound. */
void pvr_scrub_draw(const PvrBatch *b, u32 list, int autosort)
{
    ScrubDrawInfo info;
    u32 id;
    describe(&info, b, list, autosort);
    id = scrub_pick_add_draw(&info);
    if (!id || !scrub_pick_begin_draw(id, g_ps)) return;
    ID3D11DeviceContext_Draw(g_gfx.ctx, b->count, b->first);
    scrub_pick_end_draw();
}
