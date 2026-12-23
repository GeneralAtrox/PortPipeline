/* The widescreen check's cull data (wide_check.h, report-only): every perspective object a console draws, frame by
 * frame, to objects.bin in the check's folder. A game that culls against the 4:3 view never submits an object whose
 * box lies in a side strip, so the renderer cannot see the fault in one frame; port/tools/wide_cull_check.py follows
 * the objects across frames (and, given a second run with the game's cull widened, compares the two) and reports
 * kind=cull-4:3. The renderer hands over only what any backend knows: the draw's identity (its state and texture
 * hash), its box in the frame's normalised coordinates, its depth range and its vertex count.
 * Record (little-endian, 48 bytes): u32 frame, u32 verts, u64 id, f32 x0 y0 x1 y1, f32 z0 z1, u32 order, u32 vblank.
 * objects.json beside it: the 4:3 edge in frame half-widths, the frames and the console (docs/CULL_CHECK.md).
 * Nearest existing: scene_radar.c (projects each draw's points for the scene dump's radar; no history). */
#include <stdio.h>
#include <string.h>
#include "wide_check.h"
#include "present.h"
#include "console.h"

typedef struct Rec {
    u32 frame, verts;
    u64 id;
    f32 box[4], z[2];
    u32 order, pad;
} Rec;
static FILE *g_bin;
static u32 g_presented = 1, g_order, g_count;
static int g_failed;
static f32 g_edge;

/* A console whose 4:3 screen is not 1/wide_k of the frame (the Saturn rounds its side dots) says where it is. */
void wide_check_set_edge(f32 edge) { g_edge = edge; }

void wide_check_object(u64 id, f32 x0, f32 y0, f32 x1, f32 y1, f32 z0, f32 z1, u32 verts)
{
    Rec r;
    char path[512];
    if (!id || g_failed) return; /* any shape: a 4:3 run's boxes show what the game draws beyond its view */
    if (!g_bin) {
        snprintf(path, sizeof path, "%s/objects.bin", wide_check_dir());
        if (fopen_s(&g_bin, path, "wb")) {
            g_bin = NULL;
            g_failed = 1;
            return;
        }
        setvbuf(g_bin, NULL, _IOFBF, 1 << 20);
    }
    memset(&r, 0, sizeof r);
    r.frame = g_presented, r.verts = verts, r.id = id, r.order = g_order++, r.pad = port_vblank_count();
    r.box[0] = x0 < x1 ? x0 : x1, r.box[1] = y0 < y1 ? y0 : y1, r.box[2] = x0 < x1 ? x1 : x0, r.box[3] = y0 < y1 ? y1 : y0;
    r.z[0] = z0, r.z[1] = z1;
    fwrite(&r, sizeof r, 1, g_bin);
    g_count++;
}

u32 wide_check_frame(void) { return g_presented; }

void wide_check_cull_frame(u32 vblank)
{
    (void)vblank;
    g_presented++;
    g_order = 0;
}

void wide_check_cull_close(void)
{
    if (!g_bin) return;
    port_log("wide-check: cull data %u object draw(s) over %u frame(s) in objects.bin (wide_cull_check.py reads it)\n",
             g_count, g_presented - 1);
    fclose(g_bin);
    g_bin = NULL;
    char path[512];
    FILE *m;
    snprintf(path, sizeof path, "%s/objects.json", wide_check_dir());
    if (fopen_s(&m, path, "w")) return;
    fprintf(m, "{\"format\": 1, \"edge\": %.6f, \"frames\": %u, \"objects\": %u, \"console\": \"%s\", \"game\": \"%s\"}\n",
            (double)(g_edge > 0.0f ? g_edge : 1.0f / port_widescreen()), g_presented - 1, g_count,
            port_console.name ? port_console.name : "?", port_console.game ? port_console.game : "?");
    fclose(m);
}
