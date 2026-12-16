/* sat_fcap.c: the Saturn's records for the base's frame capture (frame_capture.h; console_sat.c sets PORT_CONSOLE_FCAP).
 * A recorded frame (g_fcap_on) gets, in order: pass 0 (VDP1's framebuffer): a "clear" with the framebuffer the list draws
 * into, a "draw" for each drawing command the list walk passes (sat_vdp1_list.c) with its corners, clips, colour
 * calculation, texture and box, a "skip" for each command the kit does not draw (and each past --max-draw), and a "copy"
 * with pass_000.png (the framebuffer after the list, through the sprite layer's colours); pass 1 (VDP2's picture): a
 * "draw" for each layer that can show (NBG0..NBG3, RBG0, the sprite layer, the back screen) with its priority, colour
 * calculation, colour offset and window, a "skip" for each VDP2 feature on that the composer does not draw (sat_vdp2.c's
 * head), a "copy" with pass_001.png (the picture) and the "present". Off, the hooks cost one test of g_fcap_on.
 *
 * Nearest existing: port/base/frame_capture.c - console-free (numbers and writes records); console_x360.c's records are
 * D3D draws, not VDP commands. sat_vdp.c's --v1dump logs a list as text, not the capture's records. */
#include <stdio.h>
#include <string.h>
#include "sat.h"
#include "sat_sys.h"
#include "sat_vdp.h"
#include "sat_fcap.h"
#include "sat_gpu.h"
#include "pass_dump.h"
#include "scene_dump.h"

/* A list can span several blanks. Use the base's previous-blank trigger in
 * headless runs so even a VDP2-only frame reaches sat_fcap_v2. The standalone
 * chip replay links frame_capture.c without the scene dispatcher. */
int sat_no_scene(const char *arg, const char *value) { (void)arg; (void)value; return 0; }
#ifdef _M_IX86
#pragma comment(linker, "/alternatename:_scene_dump_option=_sat_no_scene")
#else
#pragma comment(linker, "/alternatename:scene_dump_option=sat_no_scene")
#endif

static void sat_arm(void)
{
    char raw[280];
    snprintf(raw, sizeof raw, "%s\\fcap", pd.dir);
    if (scene_make_dir(raw)) fcap_arm(raw);
}

static void sat_queue(u32 after)
{
    u32 frame = pd_next(after);
    char at[16];
    if (!frame) return;
    if (frame == 1) {
        if (pd_begin(frame)) sat_arm();
        return;
    }
    int headless = 0;
    for (int i = 1; i < __argc; i++) {
        if (!strcmp(__argv[i], "--scene-dump-at")) return;
        if (!strcmp(__argv[i], "--headless")) headless = 1;
    }
    if (headless) {
        snprintf(at, sizeof at, "%u", frame - 1);
        scene_dump_option("--scene-state", "off");
        scene_dump_option("--scene-dump-at", at);
    }
}

static void __cdecl sat_queue_first(void) { sat_queue(0); }
#pragma section(".CRT$XCU", read)
__declspec(allocate(".CRT$XCU")) void (__cdecl *const sat_queue_init)(void) = sat_queue_first;

static u32 batch_draws;
static int restore_bands;
static void v1_picture(const u8 *fb);


int sat_fcap_cut;
static int g_sysx, g_sysy, g_u[4], g_lx, g_ly; /* the list's state as the recording walk has it (sat_vdp1.c's own) */
u8 sat_fcap_rgba[SAT_MAX_W * SAT_MAX_H * 4];

static u32 lw(u32 a) { return ((u32)sat_v1_vram[a & 0x7fffeu] << 8) | sat_v1_vram[(a & 0x7fffeu) + 1]; }
static int sx13(u32 v) { return (int)((s32)(v << 19) >> 19); }
static u32 R2(u32 o) { return ((u32)sat_v2_reg[o] << 8) | sat_v2_reg[o + 1]; }

void sat_fcap_disp(u32 *w, u32 *h)
{
    u32 tvmd = R2(0), hres = tvmd & 7u, vres = (tvmd >> 4) & 3u;
    *w = (hres & 2u ? 640u : 320u) + ((hres & 1u) ? (hres & 2u ? 64u : 32u) : 0u);
    *h = vres == 0 ? 224u : vres == 1 ? 240u : 256u;
}

static void reset(void) { g_sysx = g_u[2] = (int)sat_replay_v1_width() - 1, g_sysy = g_u[3] = (int)sat_replay_v1_height() - 1, g_u[0] = g_u[1] = g_lx = g_ly = 0; }

static void draw_rec(u32 cmd, u32 ctrl, int idx)
{
    static const char *prim[7] = {"sprite_normal", "sprite_scaled", "sprite_distorted", "", "polygon", "polyline", "line"};
    static const char *ccs[8] = {"replace", "shadow", "half_luminance", "half_transparent", "gouraud", "cc5", "gouraud_half_luminance", "gouraud_half_transparent"};
    static const char *cms[8] = {"bank16", "lut16", "bank64", "bank128", "bank256", "rgb", "cm6", "cm7"};
    u32 comm = ctrl & 15u, pmod = lw(cmd + 4u), size = lw(cmd + 0xau), srca = lw(cmd + 8u), clipm = (pmod >> 9) & 3u, cc = pmod & 7u, cm = (pmod >> 3) & 7u;
    int x[4], y[4], nv = comm == 6u ? 2 : 4, tw = (int)((size >> 8) & 0x3fu) * 8, th = (int)(size & 0xffu), tex = comm <= 2u, x0, y0, x1, y1;
    char texs[200] = "", un[160] = "";
    for (int i = 0; i < 4; i++) x[i] = sx13(lw(cmd + 0x0cu + 4u * (u32)i)) + g_lx, y[i] = sx13(lw(cmd + 0x0eu + 4u * (u32)i)) + g_ly;
    if (comm == 0u) x[1] = x[2] = x[0] + tw - 1, x[3] = x[0], y[1] = y[0], y[2] = y[3] = y[0] + th - 1;
    if (comm == 1u) { /* as sat_vdp1.c draws it: corners A and C, or A and the size by the zoom point */
        u32 zp = (ctrl >> 8) & 15u;
        int w = sx13(lw(cmd + 0x10u)), h = sx13(lw(cmd + 0x12u));
        x0 = x[0], y0 = y[0], x1 = x[2], y1 = y[2];
        if (zp) {
            x0 = (zp & 3u) == 1u ? x[0] : (zp & 3u) == 2u ? x[0] - w / 2 : x[0] - w;
            y0 = (zp >> 2) == 1u ? y[0] : (zp >> 2) == 2u ? y[0] - h / 2 : y[0] - h;
            x1 = x0 + w, y1 = y0 + h;
        }
        x[0] = x[3] = x0, x[1] = x[2] = x1, y[0] = y[1] = y0, y[2] = y[3] = y1;
    }
    x0 = x1 = x[0], y0 = y1 = y[0];
    for (int i = 1; i < nv; i++) x0 = x[i] < x0 ? x[i] : x0, x1 = x[i] > x1 ? x[i] : x1, y0 = y[i] < y0 ? y[i] : y0, y1 = y[i] > y1 ? y[i] : y1;
    if (tex) sprintf_s(texs, sizeof texs, "{\"srca\":%u,\"w\":%d,\"h\":%d,\"mode\":\"%s\",\"colr\":%u,\"hflip\":%u,\"vflip\":%u}", srca * 8u, tw, th, cms[cm],
                       lw(cmd + 6u), (ctrl >> 4) & 1u, (ctrl >> 5) & 1u);
    if (pmod & 0x8000u) strcat_s(un, sizeof un, "\"msb_on\",");
    if (pmod & 0x1000u) strcat_s(un, sizeof un, "\"high_speed_shrink\",");
    if (cc == 5u) strcat_s(un, sizeof un, "\"colour_calculation_5\",");
    if (tex && cm >= 6u) strcat_s(un, sizeof un, "\"colour_mode\",");
    if (tex && cm != 5u && (cc == 4u || cc >= 6u)) strcat_s(un, sizeof un, "\"gouraud_on_palette_dots\",");
    if (un[0]) un[strlen(un) - 1] = 0;
    fcap_rec("\"k\":\"draw\",\"pass_id\":0,\"draw\":%d,\"cmd\":%u,\"prim\":\"%s\",\"vtx_count\":%d,\"vtx\":[[%d,%d],[%d,%d],[%d,%d],[%d,%d]],"
             "\"target\":\"vdp1_fb\",\"viewport\":[0,0,%u,%u],\"scissor\":{\"sys\":[0,0,%d,%d],\"user\":[%d,%d,%d,%d],\"user_mode\":\"%s\"},"
             "\"blend\":\"%s%s\",\"depth\":\"list_order\",\"alpha_test\":\"%s%s\",\"cull\":\"none\",\"prog_hash\":\"%04x%04x\",\"textures\":[%s],"
             "\"bbox_px\":[%d,%d,%d,%d],\"nan_inf\":0,\"unhandled\":[%s]",
             idx, cmd, prim[comm], nv, x[0], y[0], x[1], y[1], x[2], y[2], x[3], y[3], sat_replay_v1_width(), sat_replay_v1_height(), g_sysx, g_sysy, g_u[0], g_u[1], g_u[2], g_u[3],
             (clipm & 2u) ? ((clipm & 1u) ? "outside" : "inside") : "off" /* CMDPMOD bit 10 on, bit 9 outside */, ccs[cc], (pmod & 0x100u) ? "+mesh" : "",
             !tex ? "none" : (pmod & 0x40u) ? "draw_zero" : "zero_transparent", tex && !(pmod & 0x80u) ? "+end_code" : "", pmod, ctrl, texs, x0, y0, x1, y1, un);
}

int sat_fcap_v1(u32 cmd, u32 ctrl, int n, int *nd)
{
    u32 comm = ctrl & 15u;
    int idx = -1, draw = 1;
    if (comm < 8u) idx = (*nd)++, draw = !sat_fcap_cut || idx < sat_fcap_cut;
    if (!g_fcap_on || !sat_v1_first_band()) return draw; /* the first band records; every band cuts alike */
    if (n == 1) reset();
    if (comm == 8u) g_u[0] = sx13(lw(cmd + 0x0cu)), g_u[1] = sx13(lw(cmd + 0x0eu)), g_u[2] = sx13(lw(cmd + 0x14u)), g_u[3] = sx13(lw(cmd + 0x16u));
    else if (comm == 9u) g_sysx = sx13(lw(cmd + 0x14u)), g_sysy = sx13(lw(cmd + 0x16u));
    else if (comm == 10u) g_lx = sx13(lw(cmd + 0x0cu)), g_ly = sx13(lw(cmd + 0x0eu));
    else if (comm == 3u || comm == 7u || comm > 10u) fcap_rec("\"k\":\"skip\",\"pass_id\":0,\"cmd\":%u,\"why\":\"VDP1 command %u is not drawn by the kit\"", cmd, comm);
    else if (!draw) fcap_rec("\"k\":\"skip\",\"pass_id\":0,\"draw\":%d,\"cmd\":%u,\"why\":\"max-draw %d\"", idx, cmd, sat_fcap_cut);
    else {
        if (pd.pass) {
            if (batch_draws == 32 && !sat_v1g_listing && !sat_wide_fb(sat_v1_draw_fb()))
                v1_picture(sat_v1_draw_fb());
            batch_draws++;
        }
        draw_rec(cmd, ctrl, idx);
    }
    return draw;
}

static void stats(char *out, size_t cap, const u8 *rgba, u32 w, u32 h)
{
    u32 lo = 255, hi = 0, zero = 0;
    unsigned long long sum = 0;
    for (u32 i = 0; i < w * h; i++) {
        const u8 *p = rgba + i * 4u;
        for (int c = 0; c < 3; c++) lo = p[c] < lo ? p[c] : lo, hi = p[c] > hi ? p[c] : hi, sum += p[c];
        zero += !(p[0] | p[1] | p[2]);
    }
    if (!w || !h) lo = 0;
    sprintf_s(out, cap, "\"stats\":{\"min\":%.6f,\"max\":%.6f,\"mean\":%.6f,\"pct_zero\":%.4f,\"pct_over_1\":0,\"nan_inf\":0}", lo / 255.0, hi / 255.0,
              w * h ? (double)sum / (255.0 * 3.0 * w * h) : 0.0, w * h ? 100.0 * zero / (w * h) : 0.0);
}

/* a VDP1 framebuffer word through the sprite layer's colours (SPCTL, CRAOFB, the colour memory): 0 when no dot */
static int v1_rgb(u32 w, u32 *rgb)
{
    u32 spctl = R2(0xe0), type = spctl & 15u, mode = (R2(0x0e) >> 12) & 3u, dc, idx;
    static const u32 mask[16] = {0x7ff, 0x7ff, 0x7ff, 0x7ff, 0x3ff, 0x7ff, 0x3ff, 0x1ff, 0x7f, 0x3f, 0x3f, 0x3f, 0xff, 0xff, 0xff, 0xff};
    if ((!sat_v1g_replay || type < 8u) && (spctl & 0x20u) && (w & 0x8000u)) return *rgb = sat_rgb555(w), 1;
    if ((dc = w & (!sat_v1g_replay && type >= 8u ? 0xffu : mask[type])) == 0) return 0;
    idx = (dc + ((R2(0xe6) >> 4) & 7u) * 256u) & (mode == 1u ? 2047u : 1023u);
    if (mode == 2u) {
        const u8 *c = sat_v2_cram + idx * 4u;
        *rgb = (u32)c[3] << 16 | (u32)c[2] << 8 | c[1];
    } else *rgb = sat_rgb555((u32)sat_v2_cram[idx * 2u] << 8 | sat_v2_cram[idx * 2u + 1u]);
    return 1;
}

void sat_fcap_v1_pre(const u8 *fb)
{
    int uniform = 1;
    static int pack_done;
    if (sat_fcap_pack_want && !pack_done) sat_fcap_pack_poll(fb);
    pack_done |= !sat_fcap_pack_want;
    sat_fcap_pack_want = !pack_done;
    u32 frame = sat_vblank_count() + 1;
    if (pd_next(frame - 1)) sat_fcap_pack_want = 1;
    if (pd_begin(frame)) {
        if (!g_fcap_on) sat_arm();
        /* Each batch boundary needs all rows, so walk this list in one band. */
        restore_bands = 1;
        for (int i = 1; i + 1 < __argc; i++)
            if (!strcmp(__argv[i], "--v1-bands")) restore_bands = strcmp(__argv[i + 1], "off") != 0;
        sat_v1_bands_set(0);
        batch_draws = 0;
    }
    if (!g_fcap_on) return;
    for (u32 o = 2; o < 0x40000u && uniform; o += 2) uniform = fb[o] == fb[0] && fb[o + 1] == fb[1];
    fcap_rec("\"k\":\"clear\",\"pass_id\":0,\"target\":\"vdp1_fb\",\"fill\":%u,\"uniform\":%d", (u32)fb[0] << 8 | fb[1], uniform);
}

static void v1_picture(const u8 *fb)
{
    u32 w, h, rgb;
    sat_fcap_disp(&w, &h);
    for (u32 y = 0; y < h; y++)
        for (u32 x = 0; x < w; x++) {
            u32 i = (y * w + x) * 4u;
            int on = v1_rgb(sat_replay_sprite_word(fb, w, x, y), &rgb);
            sat_fcap_rgba[i] = (u8)(on ? rgb >> 16 : 0), sat_fcap_rgba[i + 1] = (u8)(on ? rgb >> 8 : 0), sat_fcap_rgba[i + 2] = (u8)(on ? rgb : 0), sat_fcap_rgba[i + 3] = (u8)(on ? 255 : 0);
        }
    if (pd.pass) {
        pd_picture("VDP1", batch_draws, 1, w, h, sat_fcap_rgba, "\"layer\":\"VDP1\"");
        batch_draws = 0;
    }
}

void sat_fcap_v1_post(const u8 *fb)
{
    u32 w, h, fw;
    char st[256];
    int png;
    if (!g_fcap_on) return;
    if (pd.pass) sat_v1_bands_set(restore_bands);
    sat_fcap_disp(&w, &h);
    v1_picture(fb);
    png = fcap_png("pass_000", w, h, sat_fcap_rgba, w * 4u);
    stats(st, sizeof st, sat_fcap_rgba, w, h);
    fw = w > 512u && !sat_replay_v1_bytes() ? w / 2u : w;
    fcap_rec("\"k\":\"copy\",\"pass_id\":0,\"kind\":\"color\",\"src\":\"vdp1_fb\",\"src_box\":[0,0,%u,%u],\"dst_png\":\"%s\",%s", fw, h, png ? "pass_000.png" : "", st);
}

/* sat_fcap_v2 has copied the finished picture before asking for its stats.
 * Add one layer at a time using the real priority, window and blend rules.
 * Suppress nested captures and keep the original pixels for the last layer. */
void sat_fcap_stats(char *out, size_t cap, const u8 *rgba, u32 w, u32 h)
{
    static const char *const layers[] = {"BACK", "NBG3", "NBG2", "NBG1", "NBG0", "RBG0", "SPRITE"};
    static const u32 bits[] = {0, 16, 8, 4, 2, 32, 1};
    u32 mask = sat_layer_mask, frame = sat_vblank_count();
    stats(out, cap, rgba, w, h);
    if (!pd_begin(frame)) return;
    size_t bytes = (size_t)w * h * 4u;
    u8 *px = malloc(2 * bytes);
    if (px) {
        memcpy(px + bytes, sat_frame, bytes);
        g_fcap_on = 0, sat_layer_mask = 0;
        for (u32 i = 0; i < _countof(layers); i++) {
            char state[96];
            sat_layer_mask |= bits[i] & mask;
            if (i + 1 == _countof(layers)) sat_layer_mask = mask;
            sat_compose();
            for (u32 k = 0; k < w * h; k++) {
                u32 c = sat_frame[k];
                px[4*k] = (u8)(c >> 16), px[4*k+1] = (u8)(c >> 8), px[4*k+2] = (u8)c, px[4*k+3] = 255;
            }
            snprintf(state, sizeof state, "\"layer\":\"%s\",\"mask\":%u,\"bgon\":%u", layers[i], sat_layer_mask, R2(0x20));
            pd_picture(layers[i], 1, 0, w, h, i + 1 == _countof(layers) ? rgba : px, state);
        }
        memcpy(sat_frame, px + bytes, bytes);
        g_fcap_on = 1;
        free(px);
    }
    pd_finish("saturn_sh2", 0, w, h);
    sat_queue(frame);
}
