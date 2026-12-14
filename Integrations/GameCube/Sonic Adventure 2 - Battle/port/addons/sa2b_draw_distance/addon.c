#include "gc_hook.h"
#include "gc_gx_display.h"
#include "port_addon.h"
#include <math.h>

enum { OWNER = 0x53413244, RANGE = 1400, BILLBOARD_RANGE = 3200 };

/* The City Escape SET header points at the flags of the first 16-byte
 * entry. Only CARMAN and BOARD use this initializer and 700^2 radius.
 * Rooftop billboards come from SIGNS_F, a separate 2000-unit entry.
 * Scope the larger radii to SET traversal, including two-player mode. */
static void spawn(u32 addr, const TcArgs *a, GcRet *o, GcOrigFn orig, void *ctx)
{
    (void)addr; (void)ctx;
    u32 list = rd32(0x803ad62cu);
    u32 rows = list && rd16(list) == 0x66 ? rd32(list + 4) : 0;
    u32 car = rows + 0x3d * 16, board = rows + 0x4e * 16;
    if (!rows || rd32(car + 8) != rd32(board + 8) ||
        rdf32(car + 4) != 490000 || rdf32(board + 4) != 490000 ||
        gc_rel_entry(rd32(car + 8)) != 0x7eba9848u) {
        orig(a, o);
        return;
    }
    u32 sign = rows + 0x4a * 16;
    int rooftop = rdf32(sign + 4) == 4000000 && gc_rel_entry(rd32(sign + 8)) == 0x7ebaf2c8u;
    if (rooftop) wrf32(sign + 4, BILLBOARD_RANGE * BILLBOARD_RANGE);
    wrf32(car + 4, RANGE * RANGE);
    wrf32(board + 4, RANGE * RANGE);
    orig(a, o);
    wrf32(car + 4, 490000);
    wrf32(board + 4, 490000);
    if (rooftop) wrf32(sign + 4, 4000000);
}

/* Both renderers also reject distant objects independently of spawning.
 * Resolve the constant only while the owning stage REL is executing. */
static void draw(u32 addr, const TcArgs *a, GcRet *o, GcOrigFn orig, void *ctx)
{
    (void)addr; (void)ctx;
    u32 limit = gc_rel_addr(0x82a5fd50u);
    f32 saved = rdf32(limit);
    if (saved == 700) wrf32(limit, RANGE);
    orig(a, o);
    if (saved == 700) wrf32(limit, saved);
}

/* Expand only the renderer's 50-degree rejection cone. Preserve the
 * original near-object exception and other uses of the angle helper. */
static void angle(u32 addr, const TcArgs *a, GcRet *o, void *ctx)
{
    (void)addr; (void)a; (void)ctx;
    if (o->r3 < 9102 || gx_proj_hook != gx_hor_plus || !gx_display_rt ||
        g_gfx.wide_k <= 1 || gc_caller() != 0x8002b6f0u) return;
    if (o->r3 < (u32)(atan(1.19175359 * g_gfx.wide_k) * (65536.0 / 6.28318530718)))
        o->r3 = 9101;
}

static void stop(void) { gc_hook_remove(OWNER); }
static int start(void)
{
    if (gc_hook_add(OWNER, 0x800659d8u, NULL, NULL, spawn, NULL) &&
        gc_hook_add(OWNER, 0x80065c60u, NULL, NULL, spawn, NULL) &&
        gc_hook_add(OWNER, 0x7eba8c24u, NULL, NULL, draw, NULL) &&
        gc_hook_add(OWNER, 0x7ebabae4u, NULL, NULL, draw, NULL) &&
        gc_hook_add(OWNER, 0x8002b55cu, NULL, angle, NULL, NULL)) return 1;
    stop();
    return 0;
}

const PortAddon sa2b_draw_distance = {
    "sa2b_draw_distance", "Extended draw distance",
    "Show City Escape cars and billboards farther away and widen object culling with Hor+.",
    "Author's Selection", 1, PORT_ADDON_LIVE, gc_display_available, start, stop, NULL
};
