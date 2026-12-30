/* Limits for a display draw of many sprites in one primitive (a line of text, a HUD row), included by gc_gx_xf.c.
 * sprite_bounds limits a draw that is one quad and keeps its rules. Here each quad of a flat draw gets its own limits
 * (base/uv_clamp.h), and an edge on which the next quad carries the picture on stays open, so tiles still join.
 * Only where the display target is finer than the EFB: at the EFB's own size nothing is changed. A perspective draw, a
 * texture that repeats, an EFB copy and a point filter are left alone, as is a quad that is not a rectangle on screen. */
#include "uv_clamp.h"
#define SPRITE_QUADS 1024u

/* one texture generator, one stage with map 0, no colour or alpha rule that a sprite does not use */
static int sprite_candidate(void)
{
    /* Reject incompatible perspective depth tests before choosing CPU XF.
     * A perspective HUD strip uses disabled depth testing, LEQUAL or ALWAYS. */
    u32 z = g_gx.bp[0x40] & 15u;
    if (!g_gx.xf[0x1026] && (z & 1u) && z != 7 && z != 15) return 0;
    return (g_gx.xf[0x103f] & 15u) == 1 && !(g_gx.bp[0] & 0x3c00u) &&
           (g_gx.bp[0x28] & 0x7fu) == 0x40u && (g_gx.bp[0x41] & 1u) && !(g_gx.bp[0x40] & 16u);
}

static int sprite_state(void)
{
    return !gx_display_span && !gx_scene_edit && !gx_display_maps[0] && sprite_candidate();
}

/* Before texture binding, conservatively assume the map is an atlas. */
int gx_xf_sprite_candidate(u32 n)
{
    return (n == 6 || (!(n % 6u) && n / 6u <= SPRITE_QUADS && g_gx.xf[0x1026] &&
            (g_gx.bp[0x80] & 16u) && gx_display_finer())) && sprite_candidate();
}

static void sprite_row(GxVtx *v, u32 n)
{
    static UvQuad quads[SPRITE_QUADS];
    static u32 first[SPRITE_QUADS];
    u32 image = g_gx.bp[0x88], count = 0;
    f32 size[2] = {(f32)((image & 1023u) + 1), (f32)(((image >> 10) & 1023u) + 1)}, corner[6][4], lim[4];
    if (n % 6u || n / 6u > SPRITE_QUADS || !g_gx.xf[0x1026] || !(g_gx.bp[0x80] & 16u) || !gx_display_finer() || !sprite_state()) return;
    for (u32 a = 0; a < 2; ++a) {
        u32 su = (g_gx.bp[0x30 + a] & 65535u) + 1;
        if (su != 1 && (f32)su != size[a]) return;
    }
    for (u32 i = 0; i < n; i += 6) {
        u32 k = 0;
        for (; k < 6; ++k) {
            const GxVtx *p = v + i + k;
            if (!(p->pos[3] > 0) || p->pos[3] != v[i].pos[3] || p->pos[2] != v[i].pos[2] || p->uv[0][2] != 1) break;
            corner[k][0] = p->pos[0] / p->pos[3], corner[k][1] = p->pos[1] / p->pos[3];
            corner[k][2] = p->uv[0][0], corner[k][3] = p->uv[0][1];
        }
        if (k == 6 && uv_quad_read(corner, size, &quads[count])) first[count++] = i;
    }
    uv_quads_join(quads, count);
    for (u32 q = 0; q < count; ++q) {
        uv_quad_limits(&quads[q], size, lim);
        for (u32 i = first[q]; i < first[q] + 6; ++i) {
            memcpy(v[i].uv[6], lim, 2 * sizeof *lim);
            v[i].uv[6][2] = 0;
            memcpy(v[i].uv[7], lim + 2, 2 * sizeof *lim);
            v[i].uv[7][2] = 1;
        }
    }
}
