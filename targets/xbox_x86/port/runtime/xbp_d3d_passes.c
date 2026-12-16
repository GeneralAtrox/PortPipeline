/* --dump-passes F[,F2...]: one guest frame broken into passes for an agent fixing a picture (phangrade.gpu_passes.v1).
 * --dump-passes-dir DIR (default passes), --dump-passes-mode passes|draws (draws: every draw is its own pass),
 * --dump-passes-range A-B (draws A..B of the frame each get their own pass in passes mode).
 *
 * A pass is a run of draws into one target with one state: it ends at a clear, a CopyRects, a target switch, the
 * frame's end, or when the draw's state key changes (blend, depth, stencil, scissors, cull, pixel shader, a mirrored
 * transform). Each pass's target is read back as pass_NNN_rtK_dAAAA_BBBB.png, beside delta_NNN...png (4x the change
 * since that target's previous picture) and its changed pixels; passes.json lists the passes, their state and draws.
 * Off, the cost is the test of g_xbp_passes_on in each hook.
 *
 * Nearest existing: xbp_d3d_fcap.c (Copy agent prompt's frame capture) - one record per call and a PNG per resolve,
 * armed by a scene dump; this groups the draws into state passes, writes before/after pixels per pass, and is armed
 * by frame number from the command line. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "xbp_d3d.h"
#include "present.h"
#include "frame_capture.h"

#define MAX_PASSES 512u
#define MAX_DRAWS 4096u
#define MAX_PNGS 240u
#define MAX_RTS 16u

int g_xbp_passes_on, g_xbp_chan_on; /* g_xbp_chan_on: xbp_d3d_chan.c */
static u32 s_frames[8], s_nframes, s_mode_draws, s_range[2] = {1u, 0u};
static char s_dir[MAX_PATH] = "passes";

typedef struct Key {
    u32 rt, zs, blend[4], depth[3], stencil[7], scissor[6], cull, pshader, vshader, mirrored;
} Key;
typedef struct Pass {
    Key key;
    const char *kind;
    u32 first, count, rt_index, changed, upper, bbox[4], png, clear_flags, clear_argb, copy_from, w, h;
    f32x vp[6];
    u32 ps_modes, ps_compare;
    u32 tci[4], ttff[4]; /* each stage's D3DTSS_TEXCOORDINDEX and TEXTURETRANSFORMFLAGS at the pass's start */
    u32 lighting, color_vertex, diffuse_source, ps_def[60], has_def;
} Pass;
typedef struct Draw {
    u32 topo, nv, ni, pre, tex[4], c0, a_lo, a_hi; /* c0: first vertex's ARGB; a_lo..a_hi: its vertices' alpha */
} Draw;
static Pass *s_pass;
static Draw *s_draw;
static u32 s_npass, s_ndraw, s_pngs, s_open, s_frame;
static ID3D11RenderTargetView *s_rtv; /* the open pass's target */
static struct { u32 rt, w, h; u8 *rgba; } s_rts[MAX_RTS];
static u32 s_nrts;

int xbp_passes_option(const char *arg, const char *value)
{
    if (!value) return 0;
    if (!strncmp(arg, "--qa-channel-", 13)) return xbp_chan_option(arg, value); /* numbered by this unit's passes */
    if (!strncmp(arg, "--qa-", 5)) return xbp_qasnap_option(arg, value); /* xbp_main.c routes the snapshot here */
    if (!strcmp(arg, "--dump-passes")) {
        for (const char *p = value; *p && s_nframes < 8u; p = strchr(p, ',') ? strchr(p, ',') + 1 : "")
            if (atoi(p) > 0) s_frames[s_nframes++] = (u32)atoi(p);
        g_xbp_passes_on = s_nframes != 0;
    } else if (!strcmp(arg, "--dump-passes-dir")) snprintf(s_dir, sizeof s_dir, "%s", value);
    else if (!strcmp(arg, "--dump-passes-mode")) s_mode_draws = !strcmp(value, "draws");
    else if (!strcmp(arg, "--dump-passes-range")) {
        s_range[0] = (u32)atoi(value);
        s_range[1] = strchr(value, '-') ? (u32)atoi(strchr(value, '-') + 1) : s_range[0];
    } else return 0;
    return 2;
}

static int wanted(u32 frame)
{
    for (u32 i = 0; i < s_nframes; i++)
        if (s_frames[i] == frame) return 1;
    return 0;
}

/* The frame being drawn: Swap counts it only at its end */
static int active(void)
{
    if (!wanted(g_xd.frames + 1u)) return 0;
    if (!s_pass) {
        s_pass = (Pass *)calloc(MAX_PASSES, sizeof *s_pass), s_draw = (Draw *)calloc(MAX_DRAWS, sizeof *s_draw);
        if (!s_pass || !s_draw) return g_xbp_passes_on = 0, 0;
        s_frame = g_xd.frames + 1u;
        CreateDirectoryA(s_dir, NULL);
    }
    return 1;
}

static u32 rt_index(u32 rt, u32 w, u32 h)
{
    for (u32 i = 0; i < s_nrts; i++)
        if (s_rts[i].rt == rt && s_rts[i].w == w && s_rts[i].h == h) return i;
    if (s_nrts == MAX_RTS) return MAX_RTS - 1u;
    s_rts[s_nrts].rt = rt, s_rts[s_nrts].w = w, s_rts[s_nrts].h = h;
    return s_nrts++;
}

/* The target's pixels as RGBA (multisampled targets resolved first); NULL if its format is not 8-bit RGBA */
static u8 *read_target(ID3D11RenderTargetView *rtv, u32 *w, u32 *h)
{
    ID3D11Resource *res = NULL;
    ID3D11Texture2D *tex, *resolved = NULL, *staging = NULL;
    D3D11_TEXTURE2D_DESC d;
    D3D11_MAPPED_SUBRESOURCE m;
    u8 *out = NULL;
    ID3D11RenderTargetView_GetResource(rtv, &res);
    tex = (ID3D11Texture2D *)res;
    ID3D11Texture2D_GetDesc(tex, &d);
    if (d.Format != DXGI_FORMAT_R8G8B8A8_UNORM && d.Format != DXGI_FORMAT_B8G8R8A8_UNORM) goto done;
    if (d.SampleDesc.Count > 1u) {
        D3D11_TEXTURE2D_DESC r = d;
        r.SampleDesc.Count = 1, r.SampleDesc.Quality = 0, r.MipLevels = 1, r.ArraySize = 1;
        r.BindFlags = 0, r.MiscFlags = 0, r.Usage = D3D11_USAGE_DEFAULT, r.CPUAccessFlags = 0;
        if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &r, NULL, &resolved))) goto done;
        ID3D11DeviceContext_ResolveSubresource(g_gfx.ctx, (ID3D11Resource *)resolved, 0, res, 0, d.Format);
    }
    d.SampleDesc.Count = 1, d.SampleDesc.Quality = 0, d.MipLevels = 1, d.ArraySize = 1;
    d.BindFlags = 0, d.MiscFlags = 0, d.Usage = D3D11_USAGE_STAGING, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &staging))) goto done;
    ID3D11DeviceContext_CopySubresourceRegion(g_gfx.ctx, (ID3D11Resource *)staging, 0, 0, 0, 0,
                                              resolved ? (ID3D11Resource *)resolved : res, 0, NULL);
    if (FAILED(ID3D11DeviceContext_Map(g_gfx.ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &m))) goto done;
    out = (u8 *)malloc((size_t)d.Width * d.Height * 4u);
    for (u32 y = 0; out && y < d.Height; y++) {
        const u8 *row = (const u8 *)m.pData + (size_t)y * m.RowPitch;
        u8 *o = out + (size_t)y * d.Width * 4u;
        for (u32 x = 0; x < d.Width; x++) {
            int bgr = d.Format == DXGI_FORMAT_B8G8R8A8_UNORM;
            o[4u * x] = row[4u * x + (bgr ? 2u : 0u)], o[4u * x + 1u] = row[4u * x + 1u];
            o[4u * x + 2u] = row[4u * x + (bgr ? 0u : 2u)], o[4u * x + 3u] = 255u;
        }
    }
    *w = d.Width, *h = d.Height;
    ID3D11DeviceContext_Unmap(g_gfx.ctx, (ID3D11Resource *)staging, 0);
done:
    if (staging) ID3D11Texture2D_Release(staging);
    if (resolved) ID3D11Texture2D_Release(resolved);
    ID3D11Resource_Release(res);
    return out;
}

/* For xbp_d3d_chan.c: the open pass's pass_index (~0u when none), and a target's pixels as RGBA */
u32 xbp_passes_index(void) { return s_pass && s_open && s_npass ? s_npass - 1u : ~0u; }
u8 *xbp_passes_read(void *rtv, u32 *w, u32 *h) { return read_target((ID3D11RenderTargetView *)rtv, w, h); }

/* The open pass ends: its target's picture, and what changed since that target's last picture */
static void close_pass(void)
{
    Pass *p = &s_pass[s_npass - 1u];
    u32 w = 0, h = 0;
    u8 *now;
    char name[96], path[MAX_PATH + 96];
    s_open = 0;
    if (!s_rtv) return;
    now = read_target(s_rtv, &w, &h);
    ID3D11RenderTargetView_Release(s_rtv), s_rtv = NULL;
    if (!now) return;
    u32 i = rt_index(p->key.rt, w, h);
    u8 *was = s_rts[i].rgba, *delta = (u8 *)malloc((size_t)w * h * 4u);
    p->rt_index = i, p->w = w, p->h = h, p->bbox[0] = w, p->bbox[1] = h;
    for (u32 k = 0; delta && k < w * h; k++) {
        u32 d = 0;
        for (u32 ch = 0; ch < 3u; ch++) {
            int v = (int)now[4u * k + ch] - (was ? (int)was[4u * k + ch] : 0);
            u32 a = (u32)(v < 0 ? -v : v) * 4u;
            delta[4u * k + ch] = (u8)(a > 255u ? 255u : a), d |= a;
        }
        delta[4u * k + 3u] = 255u;
        if (!d) continue;
        u32 x = k % w, y = k / w;
        p->changed++, p->upper += (u32)(y < h / 2u);
        if (x < p->bbox[0]) p->bbox[0] = x;
        if (y < p->bbox[1]) p->bbox[1] = y;
        if (x + 1u > p->bbox[2]) p->bbox[2] = x + 1u;
        if (y + 1u > p->bbox[3]) p->bbox[3] = y + 1u;
    }
    if (p->changed && s_pngs < MAX_PNGS) {
        snprintf(name, sizeof name, "%03u_rt%u_d%04u_%04u.png", s_npass - 1u, i, p->first, p->first + (p->count ? p->count - 1u : 0));
        snprintf(path, sizeof path, "%s\\pass_%s", s_dir, name);
        p->png = (u32)fcap_write_png(path, w, h, now, w * 4u);
        snprintf(path, sizeof path, "%s\\delta_%s", s_dir, name);
        if (delta) fcap_write_png(path, w, h, delta, w * 4u);
        s_pngs++;
    }
    free(delta), free(was);
    s_rts[i].rgba = now;
}

static Pass *open_pass(const char *kind, const Key *key, ID3D11RenderTargetView *rtv)
{
    if (s_open) close_pass();
    if (s_npass == MAX_PASSES) return NULL;
    Pass *p = &s_pass[s_npass++];
    memset(p, 0, sizeof *p);
    p->key = *key, p->kind = kind, p->first = s_ndraw;
    memcpy(p->vp, g_xd.vp, sizeof p->vp);
    for (u32 st = 0; st < 4u; st++) p->tci[st] = g_xd.tss[st][XBP_TSS_TEXCOORD], p->ttff[st] = g_xd.tss[st][21];
    p->lighting = g_xd.lighting, p->color_vertex = g_xd.color_vertex, p->diffuse_source = g_xd.diffuse_source;
    const u32 *def = g_xd.pshader ? xbp_ps_definition(g_xd.pshader) : NULL;
    if ((p->has_def = def != NULL) != 0) memcpy(p->ps_def, def, sizeof p->ps_def);
    if (rtv) ID3D11RenderTargetView_AddRef(rtv), s_rtv = rtv, s_open = 1;
    return p;
}

static void state_key(Key *k)
{
    const u32 *rs = g_xd.simple;
    f32x m[16];
    memset(k, 0, sizeof *k);
    k->rt = g_xd.rt, k->zs = g_xd.zs, k->cull = g_xd.cull, k->pshader = g_xd.pshader, k->vshader = g_xd.vshader;
    k->blend[0] = rs[1], k->blend[1] = rs[0x11], k->blend[2] = rs[0x12], k->blend[3] = rs[0x14];
    k->depth[0] = g_xd.zenable, k->depth[1] = rs[0x17], k->depth[2] = rs[0x15];
    k->stencil[0] = g_xd.stencil;
    for (u32 i = 0; i < 6u; i++) k->stencil[1u + i] = g_xd.stencil ? rs[0x19u + i] : 0;
    k->scissor[0] = g_xd.scissor_count, k->scissor[1] = g_xd.scissor_exclusive;
    if (g_xd.scissor_count) memcpy(k->scissor + 2, g_xd.scissor_rects[0], 4u * sizeof(u32));
    if (!(g_xd.vshader & 1u)) {
        xbp_d3d_wvp(m);
        f32x det = m[0] * (m[5] * m[10] - m[6] * m[9]) - m[1] * (m[4] * m[10] - m[6] * m[8]) + m[2] * (m[4] * m[9] - m[5] * m[8]);
        k->mirrored = det < 0 ? 1u : 2u;
    }
}

void xbp_passes_clear(void *rtv, u32 flags, u32 argb)
{
    Key k;
    if (!active()) return;
    state_key(&k);
    Pass *p = open_pass("clear", &k, (ID3D11RenderTargetView *)rtv);
    if (p) p->clear_flags = flags, p->clear_argb = argb;
}

void xbp_passes_copy(u32 source, u32 dest)
{
    Key k;
    if (!active()) return;
    gfx_lock();
    state_key(&k);
    k.rt = dest;
    Pass *p = open_pass("copy_rects", &k, NULL);
    if (p) p->copy_from = source;
    gfx_unlock();
}

/* Before the draw is sent: a new pass when its state or target differs from the open one */
void xbp_passes_draw(void *rtv, int topo, const XbpHv *v, u32 nv, u32 ni, int pre)
{
    Key k;
    if (!active()) return;
    state_key(&k);
    int split = s_mode_draws || (s_ndraw >= s_range[0] && s_ndraw <= s_range[1]) ||
                (s_ndraw && s_ndraw - 1u >= s_range[0] && s_ndraw - 1u <= s_range[1]);
    Pass *p = s_npass ? &s_pass[s_npass - 1u] : NULL;
    if (!p || !s_open || split || strcmp(p->kind, "draws") || memcmp(&p->key, &k, sizeof k) ||
        s_rtv != (ID3D11RenderTargetView *)rtv)
        p = open_pass("draws", &k, (ID3D11RenderTargetView *)rtv);
    if (!p) return;
    const u32 *program = xbp_ps_definition(g_xd.pshader);
    if (program) p->ps_modes = program[54], p->ps_compare = program[42];
    p->count++;
    if (s_ndraw < MAX_DRAWS) {
        Draw *d = &s_draw[s_ndraw];
        d->topo = (u32)topo, d->nv = nv, d->ni = ni, d->pre = (u32)pre, d->c0 = v && nv ? v[0].c : 0, d->a_lo = 255u, d->a_hi = 0;
        for (u32 vi = 0; v && vi < nv; vi++) { /* v is NULL for a vertex program batch */
            u32 a = v[vi].c >> 24;
            if (a < d->a_lo) d->a_lo = a;
            if (a > d->a_hi) d->a_hi = a;
        }
        memcpy(d->tex, g_xd.tex, sizeof d->tex);
    }
    s_ndraw++;
}

static void write_json(void)
{
    char path[MAX_PATH + 16];
    FILE *f;
    snprintf(path, sizeof path, "%s\\passes.json", s_dir);
    if (fopen_s(&f, path, "w") || !f) return;
    fprintf(f, "{\"schema\":\"phangrade.gpu_passes.v1\",\"console\":\"xbox_x86\",\"frame\":%u,\"backbuffer_size\":[%u,%u],\n",
            s_frame, g_xd.bb_w, g_xd.bb_h);
    fprintf(f, "\"totals\":{\"passes\":%u,\"draws\":%u,\"pngs\":%u},\n\"passes\":[\n", s_npass, s_ndraw, s_pngs);
    for (u32 i = 0; i < s_npass; i++) {
        const Pass *p = &s_pass[i];
        const Key *k = &p->key;
        fprintf(f, "{\"pass_index\":%u,\"kind\":\"%s\",\"draw_start\":%u,\"draw_count\":%u,\"rt\":{\"handle\":\"0x%08X\","
                   "\"is_backbuffer\":%s,\"index\":%u,\"size\":[%u,%u]},\"zs\":\"0x%08X\",",
                i, p->kind, p->first, p->count, k->rt, k->rt == g_xd.backbuffer ? "true" : "false", p->rt_index, p->w, p->h, k->zs);
        if (p->changed)
            fprintf(f, "\"pass_png\":\"pass_%03u_rt%u_d%04u_%04u.png\",", i, p->rt_index, p->first, p->first + (p->count ? p->count - 1u : 0));
        fprintf(f, "\"pixel_delta\":{\"changed_pixels\":%u,\"upper_half_changed_pixels\":%u,\"changed_bbox_px\":[%u,%u,%u,%u]},",
                p->changed, p->upper, p->changed ? p->bbox[0] : 0, p->changed ? p->bbox[1] : 0, p->bbox[2], p->bbox[3]);
        if (!strcmp(p->kind, "clear")) fprintf(f, "\"clear\":{\"flags\":\"0x%X\",\"argb\":\"0x%08X\"},", p->clear_flags, p->clear_argb);
        if (!strcmp(p->kind, "copy_rects")) fprintf(f, "\"copy_from\":\"0x%08X\",", p->copy_from);
        fprintf(f, "\"state_summary\":{\"viewport\":[%g,%g,%g,%g,%g,%g],", p->vp[0], p->vp[1], p->vp[2], p->vp[3], p->vp[4], p->vp[5]);
        fprintf(f, "\"lighting\":{\"enable\":%u,\"color_vertex\":%u,\"diffuse_source\":%u},", p->lighting, p->color_vertex, p->diffuse_source);
        if (p->has_def) {
            fprintf(f, "\"ps_def\":[");
            for (u32 w = 0; w < 60u; w++) fprintf(f, "%s\"0x%08X\"", w ? "," : "", p->ps_def[w]);
            fprintf(f, "],");
        }
        fprintf(f, "\"stages\":[");
        for (u32 st = 0; st < 4u; st++)
        {
            XbpTexInfo t;
            u32 tex = p->first < MAX_DRAWS && p->count ? s_draw[p->first].tex[st] : 0;
            memset(&t, 0, sizeof t);
            if (tex) xbp_tex_info(tex, &t);
            fprintf(f, "%s{\"texcoord_index\":\"0x%X\",\"transform_flags\":\"0x%X\",\"tex\":{\"fmt\":\"0x%X\",\"size\":[%u,%u],"
                       "\"data\":\"0x%08X\",\"swizzled\":%u,\"cube\":%u,\"display\":%u}}",
                    st ? "," : "", p->tci[st], p->ttff[st], t.fmt, t.w, t.h, t.data, t.swizzled, t.cube, xbp_display_surface(tex));
        }
        fprintf(f, "],");
        fprintf(f, "\"scissors\":{\"guest_count\":%u,\"guest_exclusive\":%s,\"rect0\":[%d,%d,%d,%d],\"host_applied\":%s},",
                k->scissor[0], k->scissor[1] ? "true" : "false", (s32)k->scissor[2], (s32)k->scissor[3], (s32)k->scissor[4],
                (s32)k->scissor[5], k->scissor[0] ? "true" : "false");
        fprintf(f, "\"blend\":{\"enable\":%u,\"src\":\"0x%04X\",\"dst\":\"0x%04X\",\"op\":\"0x%04X\"},", k->blend[0], k->blend[1],
                k->blend[2], k->blend[3]);
        fprintf(f, "\"depth\":{\"enable\":%u,\"write\":%u,\"func\":\"0x%04X\"},", k->depth[0], k->depth[1], k->depth[2]);
        fprintf(f, "\"stencil\":{\"enable\":%u,\"func\":\"0x%04X\",\"ref\":%u,\"mask\":%u,\"fail_op\":\"0x%04X\",\"zfail_op\":\"0x%04X\","
                   "\"zpass_op\":\"0x%04X\"},",
                k->stencil[0], k->stencil[1], k->stencil[2], k->stencil[3], k->stencil[4], k->stencil[5], k->stencil[6]);
        fprintf(f, "\"cull\":{\"mode\":\"0x%04X\",\"wvp_det3x3_negative\":%s},\"pshader\":\"0x%08X\",\"ps_texture_modes\":\"0x%08X\","
                   "\"ps_compare_mode\":\"0x%08X\",\"vshader\":\"0x%08X\"},\"draws\":[",
                k->cull, k->mirrored == 1u ? "true" : k->mirrored == 2u ? "false" : "null", k->pshader, p->ps_modes, p->ps_compare, k->vshader);
        for (u32 d = p->first; d < p->first + p->count && d < MAX_DRAWS; d++) {
            const Draw *w = &s_draw[d];
            fprintf(f, "%s{\"draw_index\":%u,\"prim\":%u,\"verts\":%u,\"indices\":%u,\"pretransformed\":%u,"
                       "\"tex\":[\"0x%08X\",\"0x%08X\",\"0x%08X\",\"0x%08X\"],\"c0\":\"0x%08X\",\"alpha\":[%u,%u]}",
                    d == p->first ? "" : ",", d, w->topo, w->nv, w->ni, w->pre, w->tex[0], w->tex[1], w->tex[2], w->tex[3], w->c0, w->a_lo, w->a_hi);
        }
        fprintf(f, "]}%s\n", i + 1u < s_npass ? "," : "");
    }
    fprintf(f, "]}\n");
    fclose(f);
}

/* At Swap, before the frame is shown: the last pass ends and the record is written */
void xbp_passes_present(void)
{
    if (!s_pass || g_xd.frames != s_frame) return;
    gfx_lock();
    if (g_xbp_chan_on) xbp_chan_flush();
    if (s_open) close_pass();
    gfx_unlock();
    write_json();
    port_log("passes: frame %u: %u passes, %u draws, %u pictures in %s\n", s_frame, s_npass, s_ndraw, s_pngs, s_dir);
    for (u32 i = 0; i < s_nrts; i++) free(s_rts[i].rgba), s_rts[i].rgba = NULL;
    free(s_pass), free(s_draw);
    s_pass = NULL, s_draw = NULL, s_npass = s_ndraw = s_pngs = s_nrts = 0;
}
