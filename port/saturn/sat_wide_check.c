/* The Saturn's part of the widescreen check's cull data (base/wide_check.h, report-only): each VDP1 polygon and
 * distorted sprite, the commands SGL's 3D draws, with its box in the wide frame. VDP1 is screen space only: there is no
 * depth and no object, so each command is an object of its own, known by its look (draw mode, colour, texture and its
 * size); port/tools/wide_cull_check.py follows them across frames by that and the nearest box. Normal and scaled
 * sprites are 2D (menus, text, HUD) and are left out. Called from sat_vdp1.c sat_v1_cmd with --wide-check, on the
 * walk that logs only (one walk a list). Nearest existing: sat_v1g_rec.c sat_v1g_cmd (the same corner reading). */
#include "sat.h"
#include "sat_vdp.h"
#include "wide_check.h"

static int g_lx, g_ly;

static u32 word(u32 a) { return ((u32)sat_v1_vram[a & 0x7fffeu] << 8) | sat_v1_vram[(a & 0x7fffeu) + 1]; }
static int s13(u32 v) { return (int)((s32)(v << 19) >> 19); }

void sat_wide_check_cmd(u32 cmd, u32 ctrl)
{
    u32 comm = ctrl & 15u, key[4];
    int ox = sat_wide_ox, sw = (int)sat_wide_sw;
    f32 w = (f32)(sw + 2 * ox), x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    if (comm == 10u) g_lx = s13(word(cmd + 0x0cu)), g_ly = s13(word(cmd + 0x0eu));
    if ((comm != 2u && comm != 4u) || ox <= 0 || sw <= 0) return;
    for (u32 i = 0; i < 4u; i++) {
        f32 x = (f32)(s13(word(cmd + 0x0cu + 4u * i)) + g_lx + ox), y = (f32)(s13(word(cmd + 0x0eu + 4u * i)) + g_ly);
        x = 2.0f * x / w - 1.0f, y = 1.0f - 2.0f * y / 240.0f; /* 240 lines: only the sides are measured exactly */
        x0 = x < x0 ? x : x0, x1 = x > x1 ? x : x1, y0 = y < y0 ? y : y0, y1 = y > y1 ? y : y1;
    }
    key[0] = ctrl & 0x7ff0u, key[1] = word(cmd + 4u), key[2] = comm == 4u ? word(cmd + 6u) : word(cmd + 8u);
    key[3] = comm == 4u ? 0u : word(cmd + 0x0au);
    wide_check_set_edge((f32)sw / w);
    wide_check_object(wide_check_hash(key, sizeof key, 0x736174ull), x0, y0, x1, y1, 0.0f, 0.0f, 4u);
}

void sat_wide_check_begin(void) { g_lx = g_ly = 0; }
