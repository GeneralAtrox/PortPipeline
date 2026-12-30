/* The Mega Drive's side of a scene dump (Copy agent prompt): the VDP's and 68000's state for capture.json, the per-frame
 * figures, and the captured frame: the VDP's memories as blobs, its four layers each drawn alone (plane B, plane A, the
 * window, the sprites; transparent where the layer has nothing) and the finished picture. The layers are made from the
 * memory at the frame's end and without scrolling, so a raster effect shows only its last state. The Z80, YM2612 and PSG
 * are in the save state's "chips" block.
 *
 * Nearest existing: video.h (draws the picture line by line with priorities and shadow; it keeps no layer apart). */
#include "gen_fcap.h"
#include "gen_hook.h"
#include "console.h"
#include "scene_json.h"
#define SAT_H
#include "../../port/saturn/sat_m68k.h"

#include <stdlib.h>
#include <string.h>

extern u8 cram[128], vsram[128];
static const char *const k_layers[4] = {"plane_b", "plane_a", "window", "sprites"};

static u32 word(u32 at) { return vram[at & 65535] * 256u + vram[(at + 1) & 65535]; }

static u32 colour(u32 index)
{
    u32 c = cram[index * 2] * 256u + cram[index * 2 + 1];
    return (c & 14) * 18 | ((c >> 4) & 14) * 18 << 8 | ((c >> 8) & 14) * 18 << 16 | 0xff000000u;
}

/* One 8 x 8 (8 x 16 in double resolution) pattern at x, y; a pixel already there stays (the first sprite wins) */
static void pattern(u32 *to, u32 w, u32 h, s32 x, s32 y, u32 tile, u32 tall)
{
    u32 at = (tile & 2047) * tall * 4;
    for (u32 v = 0; v < tall; v++)
        for (u32 u = 0; u < 8; u++) {
            u32 row = tile & 4096 ? tall - 1 - v : v, col = tile & 2048 ? 7 - u : u;
            u32 two = vram[(at + row * 4 + col / 2) & 65535], pixel = col & 1 ? two & 15 : two >> 4;
            s32 px = x + (s32)u, py = y + (s32)v;
            if (!pixel || px < 0 || py < 0 || px >= (s32)w || py >= (s32)h || to[(u32)py * w + (u32)px]) continue;
            to[(u32)py * w + (u32)px] = colour((tile >> 9 & 48) | pixel);
        }
}

static void sprites(u32 *to, u32 w, u32 h, u32 tall)
{
    u32 base = (regs[5] & (w >= 320 ? 126u : 127u)) * 512u, most = w >= 320 ? 80 : 64, link = 0;
    s32 top = tall == 16 ? 256 : 128;
    for (u32 n = 0; n < most; n++) {
        u32 at = base + link * 8, size = vram[(at + 2) & 65535], tile = word(at + 4);
        u32 cols = (size >> 2 & 3) + 1, rows = (size & 3) + 1;
        s32 y = (s32)(word(at) & 1023) - top, x = (s32)(word(at + 6) & 511) - 128;
        for (u32 c = 0; c < cols; c++)
            for (u32 r = 0; r < rows; r++) {
                u32 cc = tile & 2048 ? cols - 1 - c : c, rr = tile & 4096 ? rows - 1 - r : r;
                pattern(to, w, h, x + (s32)(c * 8), y + (s32)(r * tall), (tile & 0xf800) | ((tile + cc * rows + rr) & 2047), tall);
            }
        link = vram[(at + 3) & 65535] & 127;
        if (!link || link >= most) break;
    }
}

static void layer(u32 kind, u32 screen_w, u32 screen_h)
{
    static const u32 cells[4] = {32, 64, 32, 128};
    u32 tall = (regs[12] & 6) == 6 ? 16 : 8, cols = cells[regs[16] & 3], rows = cells[regs[16] >> 4 & 3], base, w, h;
    char name[16];
    u32 *to;
    if (kind == 2) cols = screen_w >= 320 ? 64 : 32, rows = 32;
    base = kind == 0 ? (regs[4] & 7u) * 8192u : kind == 1 ? (regs[2] & 56u) * 1024u : (regs[3] & (screen_w >= 320 ? 60u : 62u)) * 1024u;
    w = kind == 3 ? screen_w : cols * 8, h = kind == 3 ? screen_h : rows * tall;
    if (!w || !h || (to = (u32 *)calloc((size_t)w * h, 4)) == NULL) return;
    if (kind == 3) sprites(to, w, h, tall);
    else
        for (u32 r = 0; r < rows; r++)
            for (u32 c = 0; c < cols; c++) pattern(to, w, h, (s32)(c * 8), (s32)(r * tall), word(base + (r * cols + c) * 2), tall);
    snprintf(name, sizeof name, "pass_%03u", kind);
    int stored = fcap_png(name, w, h, (const u8 *)to, w * 4);
    fcap_rec("\"k\":\"pass\",\"name\":\"%s\",\"png\":\"%s%s\",\"size\":[%u,%u],\"table\":\"%04x\"", k_layers[kind], stored ? name : "",
             stored ? ".png" : "", w, h, kind == 3 ? (regs[5] & 127u) * 512u : base);
    free(to);
}

void gen_fcap_frame(const u32 *picture, u32 width, u32 height)
{
    u32 *rgba;
    fcap_blob("vdp_vram.bin", vram, 65536);
    fcap_blob("vdp_cram.bin", cram, sizeof cram);
    fcap_blob("vdp_vsram.bin", vsram, sizeof vsram);
    fcap_blob("vdp_regs.bin", regs, 32);
    for (u32 i = 0; i < 4; i++) layer(i, width > 320 ? 320 : width, height);
    fcap_rec("\"k\":\"present\",\"size\":[%u,%u]", width, height);
    if (!width || !height || (rgba = (u32 *)malloc((size_t)width * height * 4)) == NULL) return;
    for (u32 i = 0; i < width * height; i++) {
        u32 c = picture[i];
        rgba[i] = (c >> 16 & 255) | (c & 0xff00) | (c & 255) << 16 | 0xff000000u;
    }
    fcap_final_rgba(width, height, (const u8 *)rgba, width * 4);
    free(rgba);
}

void console_scene_extra(struct Json *j)
{
    json_f(j, ",\n    \"m68k\": {\"pc\": \"%06x\", \"sr\": \"%04x\", \"d\": [", m68k.pc & 0xffffffu, m68k.sr);
    for (u32 i = 0; i < 8; i++) json_f(j, "%s\"%08x\"", i ? ", " : "", m68k.d[i]);
    json_put(j, "], \"a\": [");
    for (u32 i = 0; i < 8; i++) json_f(j, "%s\"%08x\"", i ? ", " : "", m68k.a[i]);
    json_put(j, "]},\n    \"vdp\": {\"regs\": \"");
    for (u32 i = 0; i < 24; i++) json_f(j, "%02x", regs[i]);
    json_f(j, "\", \"display\": %u, \"width\": %u, \"dma\": {\"source\": \"%06x\", \"words\": %u, \"kind\": %u}}", regs[1] >> 6 & 1,
           regs[12] & 1 ? 320u : 256u, (regs[21] | (u32)regs[22] << 8 | (u32)(regs[23] & 127) << 16) * 2, regs[19] | (u32)regs[20] << 8, regs[23] >> 6);
}

static void telemetry(ConsoleTelemetry *t, struct Json *x)
{
    u32 late;
    t->underruns = gen_host_audio(&late);
    json_f(x, ",\"vdp\":{\"display\":%u,\"mode\":\"%02x%02x\"},\"audio\":{\"late\":%u}", regs[1] >> 6 & 1, regs[0], regs[12], late);
}
void gen_telemetry_begin(void) { console_telemetry = telemetry; }
