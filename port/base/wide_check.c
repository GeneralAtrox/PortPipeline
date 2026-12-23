/* The widescreen artifact check (wide_check.h): its options, the draw detector, coalescing findings into runs, the
 * proof log lines and the crops. The image detectors are in wide_check_image.c, the cull statistic in
 * wide_check_cull.c. Nothing here runs unless --wide-check is given. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wide_check.h"
#include "present.h"
#include "console.h"
#include "frame_capture.h"

int g_wide_check, g_wide_unfill;
static const char *g_dir = "wide_check";
static u32 g_crops = 8, g_crops_done, g_frames, g_findings;
static int g_calibrate, g_started, g_verbose;
static FILE *g_out;
static const char *g_shots; /* --wide-check-shots F,F,...: whole frames by the cull data's frame number */

enum { RUNS = 256, GAP = 30 };
typedef struct Run {
    WideFinding f;
    u32 first, last, frames, crop; /* crop: written at this frame's present */
    int open;
} Run;
static Run g_runs[RUNS];

static ID3D11Texture2D *g_stage;
static u8 *g_pixels;
static u32 g_stage_w, g_stage_h;

extern int g_wide_cull_off; /* present_wide.c */
int wide_check_option(const char *arg, const char *value)
{
    if (!strcmp(arg, "--wide-check-cull-off")) return g_wide_cull_off = 1;
    if (!strcmp(arg, "--wide-cull-only") && value) return port_wide_cull_only(value);
    if (!strcmp(arg, "--wide-check")) return g_wide_check = 1;
    if (!strcmp(arg, "--wide-check-unfilled")) return g_wide_check = g_wide_unfill = 1;
    if (!strcmp(arg, "--wide-check-calibrate")) return g_wide_check = g_calibrate = 1;
    if (!strcmp(arg, "--wide-check-verbose")) return g_wide_check = g_verbose = 1;
    if (!strcmp(arg, "--wide-check-dir") && value) return g_dir = value, 2;
    if (!strcmp(arg, "--wide-check-crops") && value) return g_crops = (u32)strtoul(value, NULL, 10), 2;
    if (!strcmp(arg, "--wide-check-shots") && value) return g_wide_check = 1, g_shots = value, 2;
    return 0;
}

const char *wide_check_dir(void) { return g_dir; }
int wide_check_calibrating(void) { return g_calibrate; }

u64 wide_check_hash(const void *p, size_t n, u64 h)
{
    const u8 *b = (const u8 *)p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

static const f32 k_black[4] = {0, 0, 0, 1}, k_sentinel[4] = {1, 0, 1, 1};
const f32 *wide_check_clear_rgba(void) { return g_wide_unfill ? k_sentinel : k_black; }

static void write_line(const Run *r)
{
    char line[400];
    snprintf(line, sizeof line, "wide-check: game=\"%s\" frame=%u-%u frames=%u detector=%s id=%016llx %s",
             port_console.game ? port_console.game : "?", r->first, r->last, r->frames, r->f.detector,
             (unsigned long long)r->f.id, r->f.text);
    port_log("%s\n", line);
    if (g_out) fprintf(g_out, "%s\n", line), fflush(g_out);
}

static void close_all(void)
{
    for (u32 i = 0; i < RUNS; i++)
        if (g_runs[i].open) write_line(&g_runs[i]), g_runs[i].open = 0;
    wide_check_cull_close();
    port_log("wide-check: done, %u frame(s) checked, %u finding(s)\n", g_frames, g_findings);
    if (g_out) fprintf(g_out, "wide-check: done frames=%u findings=%u\n", g_frames, g_findings), fclose(g_out);
    g_out = NULL;
}

static void start(void)
{
    char path[512];
    if (g_started) return;
    g_started = 1;
    CreateDirectoryA(g_dir, NULL);
    snprintf(path, sizeof path, "%s/wide_check.txt", g_dir);
    if (fopen_s(&g_out, path, "w")) g_out = NULL;
    atexit(close_all);
    port_log("wide-check: on (%s), writing to %s\n", g_wide_unfill ? "with the sentinel clear" : "draws and seams", g_dir);
}

void wide_check_report(const WideFinding *f)
{
    u32 frame = port_vblank_count(), i, slot = RUNS;
    start();
    for (i = 0; i < RUNS; i++) {
        Run *r = &g_runs[i];
        if (r->open && r->f.id == f->id && !strcmp(r->f.detector, f->detector)) {
            if (r->last != frame) r->frames++;
            r->last = frame;
            return;
        }
        if (!r->open && slot == RUNS) slot = i;
    }
    if (slot == RUNS) return; /* full: the oldest runs are still open; nothing is lost but this one's line */
    g_runs[slot] = (Run){*f, frame, frame, 1, 0, 1};
    g_findings++;
    if (g_crops_done < g_crops) g_runs[slot].crop = ++g_crops_done;
}

static int x_on_edge(f32 x, f32 e, f32 tol) { return x <= e + tol && x >= e * 0.92f - tol; }

void wide_check_draw(const WideDraw *d)
{
    f32 wk = port_widescreen(), tk = port_tallscreen(), e = 1.0f / wk, eh = 1.0f / tk, tol = 0.02f * e;
    f32 x0 = fminf(d->x0, d->x1), x1 = fmaxf(d->x0, d->x1), y0 = fminf(d->y0, d->y1), y1 = fmaxf(d->y0, d->y1);
    f32 cx0 = fmaxf(x0, d->sx0), cx1 = fminf(x1, d->sx1), cy0 = fmaxf(y0, d->sy0), cy1 = fminf(y1, d->sy1);
    WideFinding f = {"draw", 0, "", {0}};
    const char *kind = NULL;
    if (wk <= 1.01f || cx1 <= cx0 || cy1 <= cy0) return;
    if (g_verbose)
        port_log("wide-check: v%u draw=%u %s flat=%d box=[%.3f,%.3f]x[%.3f,%.3f] sc=[%.3f,%.3f]x[%.3f,%.3f] %s\n",
                 port_vblank_count(), d->index, d->what, d->flat, x0, x1, y0, y1, d->sx0, d->sx1, d->sy0, d->sy1,
                 d->detail ? d->detail : "");
    /* An edge "on" the old 4:3 edge: at it, or inside it by an overscan inset (up to 8% of the half-width, about 13
     * of 320 pixels: DK64 scissors 10 pixels in). The widened edge is far outside that. */
    int on_edges = x_on_edge(-cx0, e, tol) && x_on_edge(cx1, e, tol);
    int scissor43 = x_on_edge(-d->sx0, e, tol) && x_on_edge(d->sx1, e, tol) && d->sy1 - d->sy0 >= 1.6f * eh;
    /* Geometry cut by a 4:3 scissor is the scissor's finding, even a flat draw that was widened. */
    if (scissor43 && (x0 < d->sx0 - tol || x1 > d->sx1 + tol)) kind = "scissor-4:3";
    else if (d->flat && on_edges && cy1 - cy0 >= 1.6f * eh) kind = "flat-4:3";
    else if (d->flat && on_edges && cy1 - cy0 >= 0.1f * eh) kind = "band-4:3";
    if (!kind) return;
    /* A scissor finding is the scissor's, whatever draws through it; a flat one is the draw's. */
    f.id = wide_check_hash(kind, strlen(kind), 1469598103934665603ull);
    f.id = kind[0] == 's' ? wide_check_hash(&d->sx0, sizeof(f32) * 4, f.id) : wide_check_hash(&d->id, sizeof d->id, f.id);
    snprintf(f.text, sizeof f.text,
             "kind=%s draw=%u what=%s box=[%.3f,%.3f]x[%.3f,%.3f] scissor=[%.3f,%.3f] edge43=%.3f flat=%d blend=%d "
             "colour=%08x tex=%ux%u %s",
             kind, d->index, d->what ? d->what : "?", x0, x1, y0, y1, d->sx0, d->sx1, e, d->flat, d->blend, d->colour,
             d->tex_w, d->tex_h, d->detail ? d->detail : "");
    f.crop[0] = cx0, f.crop[1] = -cy1, f.crop[2] = cx1, f.crop[3] = -cy0;
    wide_check_report(&f);
}

void wide_check_d3d_scissor(f32 s[4])
{
    D3D11_RECT r;
    UINT n = 1;
    ID3D11RasterizerState *rs = NULL;
    D3D11_RASTERIZER_DESC d = {0};
    f32 w = (f32)g_gfx.draw_w, h = (f32)g_gfx.draw_h;
    s[0] = s[1] = -1.0f, s[2] = s[3] = 1.0f;
    ID3D11DeviceContext_RSGetState(g_gfx.ctx, &rs);
    if (rs) ID3D11RasterizerState_GetDesc(rs, &d), ID3D11RasterizerState_Release(rs);
    if (!d.ScissorEnable || !w || !h) return;
    ID3D11DeviceContext_RSGetScissorRects(g_gfx.ctx, &n, &r);
    if (!n) return;
    s[0] = 2.0f * (f32)r.left / w - 1.0f, s[2] = 2.0f * (f32)r.right / w - 1.0f;
    s[1] = 1.0f - 2.0f * (f32)r.bottom / h, s[3] = 1.0f - 2.0f * (f32)r.top / h;
}

void wide_check_copy(u32 index, u64 id, u32 src_w, u32 full_w, const char *what)
{
    f32 wk = port_widescreen();
    WideFinding f = {"draw", 0, "", {-1, -1, 1, 1}};
    if (wk <= 1.01f || !full_w || fabsf((f32)src_w / (f32)full_w - 1.0f / wk) > 0.03f) return;
    f.id = wide_check_hash("copy", 4, id);
    snprintf(f.text, sizeof f.text, "kind=copy-4:3 draw=%u what=%s width=%u of %u", index, what ? what : "?", src_w,
             full_w);
    wide_check_report(&f);
}

/* A strip around each old edge, side by side, from the read-back frame: what a reader looks at first. */
static void write_crop(const Run *r, const u8 *px, u32 stride, u32 w, u32 h, const u32 scr[4])
{
    char path[512];
    u32 half = w / 16u, cw = 4u * half;
    u8 *out = (u8 *)malloc((size_t)cw * h * 4u);
    if (!out) return;
    for (u32 y = 0; y < h; y++)
        for (u32 x = 0; x < cw; x++) {
            u32 edge = x < 2u * half ? scr[0] : scr[0] + scr[2];
            int sx = (int)edge - (int)half + (int)(x % (2u * half));
            u8 *o = out + ((size_t)y * cw + x) * 4u;
            if (sx < 0 || sx >= (int)w) memset(o, 0, 4);
            else memcpy(o, px + (size_t)y * stride + (size_t)sx * 4u, 4);
            o[3] = 255;
            if (x == 2u * half) o[0] = 255, o[1] = o[2] = 255; /* the join */
        }
    snprintf(path, sizeof path, "%s/crop%02u_%s_f%u.png", g_dir, r->crop, r->f.detector, r->first);
    fcap_write_png(path, cw, h, out, cw * 4u);
    free(out);
    if (r->crop <= 2u) { /* the whole frame for the first two */
        snprintf(path, sizeof path, "%s/frame%02u_%s_f%u.png", g_dir, r->crop, r->f.detector, r->first);
        fcap_write_png(path, w, h, px, stride);
    }
}

static int read_back(u32 *stride)
{
    D3D11_TEXTURE2D_DESC d;
    D3D11_MAPPED_SUBRESOURCE m = {0};
    u32 w = g_gfx.frame_w, h = g_gfx.frame_h;
    if (!g_gfx.frame || !w || !h) return 0;
    if (!g_stage || g_stage_w != w || g_stage_h != h) {
        if (g_stage) ID3D11Texture2D_Release(g_stage);
        g_stage = NULL;
        free(g_pixels);
        g_pixels = (u8 *)malloc((size_t)w * h * 4u);
        ID3D11Texture2D_GetDesc(g_gfx.frame, &d);
        d.Usage = D3D11_USAGE_STAGING, d.BindFlags = 0, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ, d.MiscFlags = 0;
        if (!g_pixels || FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, NULL, &g_stage))) return 0;
        g_stage_w = w, g_stage_h = h;
    }
    ID3D11DeviceContext_CopyResource(g_gfx.ctx, (ID3D11Resource *)g_stage, (ID3D11Resource *)g_gfx.frame);
    if (FAILED(ID3D11DeviceContext_Map(g_gfx.ctx, (ID3D11Resource *)g_stage, 0, D3D11_MAP_READ, 0, &m))) return 0;
    for (u32 y = 0; y < h; y++) memcpy(g_pixels + (size_t)y * w * 4u, (const u8 *)m.pData + (size_t)y * m.RowPitch, w * 4u);
    ID3D11DeviceContext_Unmap(g_gfx.ctx, (ID3D11Resource *)g_stage, 0);
    *stride = w * 4u;
    return 1;
}

/* A frame the cull check asked for (cull_check.py, for the before/after picture): numbered as objects.bin numbers them. */
static void shot(u32 stride)
{
    char path[512];
    u32 at = wide_check_frame();
    for (const char *s = g_shots; s && *s;) {
        char *end;
        u32 f = (u32)strtoul(s, &end, 10);
        if (end == s) return;
        if (f == at) {
            snprintf(path, sizeof path, "%s/shot_%u.png", g_dir, f);
            fcap_write_png(path, g_gfx.frame_w, g_gfx.frame_h, g_pixels, stride);
            return;
        }
        s = *end == ',' ? end + 1 : end;
    }
}

void wide_check_present(void)
{
    u32 frame = port_vblank_count(), stride = 0, scr[4];
    if (port_extra_drawing()) return; /* an in-between frame: the tick's own frame is checked */
    start();
    g_frames++;
    gfx_screen_rect(g_gfx.frame_w, g_gfx.frame_h, g_gfx.wide_k, g_gfx.tall_k, scr);
    gfx_lock();
    int ok = read_back(&stride);
    gfx_unlock();
    if (ok) wide_check_image(g_pixels, stride, g_gfx.frame_w, g_gfx.frame_h, scr, frame);
    if (ok && g_shots) shot(stride);
    for (u32 i = 0; i < RUNS; i++) {
        Run *r = &g_runs[i];
        if (r->open && r->crop && !(r->crop & 0x80000000u) && r->first == frame && ok)
            write_crop(r, g_pixels, stride, g_gfx.frame_w, g_gfx.frame_h, scr), r->crop |= 0x80000000u;
        if (r->open && frame - r->last > GAP) write_line(r), r->open = 0;
    }
    wide_check_cull_frame(frame);
}
