/* Hor+ widens the drawn scene, but a title that culls against its own 4:3 frustum still drops what lies wholly in
 * the side strips, so it pops in and out there. For a title listed here the frustum builder is run a second time with
 * its horizontal field of view widened by the Hor+ factor (the tangent of the half angle times xbp_d3d_scene_widen),
 * and only the side planes of that run are kept: the projection, the view, the field of view itself and every other
 * plane stay the title's own, so only what the cull test lets through changes. Nothing runs at 4:3 (factor 1) or with
 * --wide-check-cull-off (the cull check's 4:3 run). Included once, by xbp_display.c, beside the Hor+ add-on.
 * Nearest existing: addons/hitz_desktop (NHL Hitz re-runs ExtractFrustum with a narrowed projection scale and gives
 * the wide planes to one test only); this is the same mechanism as one table for any title. */
#if __has_include("xbp_native_c.h")
#include "xbp_native_c.h"
#endif

#ifdef XBP_NATIVE_C
/* Native view code owns the frustum even when the builder is inlined
 * into its caller. Never register a temporary culling callback. */
static void wide_cull_start(void) {}
static void wide_cull_stop(void) {}
#else
#include <math.h>
#include "xbp_d3d.h"
#include "xbp_hook.h"
#include "base.h"

extern int g_wide_cull_off; /* port/base/present_wide.c */

typedef struct WideCull {
    const char *xbe;      /* the title's XBE digest (xbp_disc_digest) */
    u32 fn;               /* its frustum builder, called with the camera in ecx */
    u32 fov;              /* camera offset of the horizontal field of view in degrees that the builder reads */
    u32 frustum, size;    /* camera offset and length of everything the builder writes from the field of view */
    u32 keep, keep_size;  /* the side planes, inside that: taken from the widened run */
} WideCull;

static const WideCull k_wide_cull[] = {
    /* MechAssault: camera apply 0x390f0 calls 0x381b0, which turns the left and right plane normals by -/+ half of
     * [cam+0x88] degrees (0x3829f, x 0x2ea0d8 = -0.0087266). The frustum at cam+0xa4 is the eye and six planes of
     * 0x1c bytes (near, far, left at +0xe8, right, top, bottom); the sphere test 0x1f9490 reads it in the draw pass. */
    {"7222e438b256c94f5997aca8e50ce191cc8501ec08517a0b9a0400b7f77e5bce", 0x381b0u, 0x88u, 0xa4u, 0xb4u, 0xe8u, 0x38u},
};

static const WideCull *s_wide_cull;
static u32 s_wide_cull_runs;

static void wide_cull_copy(u32 guest, u8 *host, u32 n, int to_guest)
{
    for (u32 i = 0; i < n; i += 4) {
        u32 v;
        if (to_guest) memcpy(&v, host + i, 4), wr32(guest + i, v);
        else v = rd32(guest + i), memcpy(host + i, &v, 4);
    }
}

static void wide_cull_around(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    const WideCull *t = (const WideCull *)ctx;
    float widen = xbp_d3d_scene_widen(), fov, wide;
    u32 cam = cpu->ecx, saved, bits;
    u8 narrow[0x100], side[0x100];
    XbCpu entry = *cpu, after;
    (void)addr;
    orig(cpu);
    if (widen <= 1.0f || g_wide_cull_off || t->size > sizeof narrow || t->keep_size > sizeof side) return;
    saved = rd32(cam + t->fov);
    memcpy(&fov, &saved, sizeof fov);
    if (!(fov > 0.0f && fov < 179.0f)) return;
    wide = 2.0f * atanf(widen * tanf(fov * 0.00872664626f)) * 57.2957795f;
    if (wide > 179.0f) wide = 179.0f;
    after = *cpu;
    wide_cull_copy(cam + t->frustum, narrow, t->size, 0);
    memcpy(&bits, &wide, sizeof bits);
    wr32(cam + t->fov, bits);
    *cpu = entry; /* the builder writes only the frustum (and copies that do not depend on the field of view) */
    orig(cpu);
    *cpu = after;
    wr32(cam + t->fov, saved);
    wide_cull_copy(cam + t->keep, side, t->keep_size, 0);
    wide_cull_copy(cam + t->frustum, narrow, t->size, 1);
    wide_cull_copy(cam + t->keep, side, t->keep_size, 1);
    if (!s_wide_cull_runs++) port_log("wide cull: %08x widened (field of view %.2f -> %.2f, Hor+ %.3f)\n", t->fn, fov, wide, widen);
}

static void wide_cull_start(void)
{
    for (u32 i = 0; i < sizeof k_wide_cull / sizeof *k_wide_cull && !s_wide_cull; i++)
        if (!strcmp(xbp_disc_digest, k_wide_cull[i].xbe) &&
            xbp_hook_add(0x5743554cu, k_wide_cull[i].fn, NULL, NULL, wide_cull_around, (void *)&k_wide_cull[i]))
            s_wide_cull = &k_wide_cull[i];
}

static void wide_cull_stop(void)
{
    if (s_wide_cull) xbp_hook_remove(0x5743554cu);
    s_wide_cull = NULL;
}
#endif
