/* PAL v2. 137af0 visits every camera, then every HUD. Keep that order and
 * the same guest work on every peer. Only the back-buffer submission filter
 * knows the local controller. No final-image sampling or copied HUD pixels. */
#include "xbp_d3d.h"
#define DR_VIEW 0x44525657u
static struct {
    u32 index, count, local;
    int hud;
} dr_pass;

static int dr_hidden(float *offset_x)
{
    (void)offset_x;
    if (g_xd.rt != g_xd.backbuffer) return 0;
    if (dr_pass.hud) return dr_pass.hud != (int)dr_pass.local + 1;
    u32 i = rd32(dr_pass.index);
    return i < dr_pass.count && i != dr_pass.local;
}

/* Team assignments need not be in pad order. 13c480 links the human
 * controller back to its view. Retain the slot while the player is down. */
static u32 dr_controller(u32 i)
{
    u32 view = rd32(0x26b6c0 + i * 4);
    if (!view || !xbp_ram(view, 0xf4)) return ~0u;
    u32 actor = rd32(view + 0xf0);
    if (!actor || !xbp_ram(actor, 0xe00)) return ~0u;
    u32 human = rd32(actor + 0xdf0);
    if (!human || !xbp_ram(human, 0x50) || rd32(human + 0x48) != view) return ~0u;
    return rd32(human + 0x4c);
}

static void dr_one_hud(XbCpu *c, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr; (void)ctx;
    if (!dr_pass.count || rd32(c->esp) != 0x1397b9) {
        orig(c);
        return;
    }
    u32 hud = rd32(c->esp + 4), count = rd32(DR_MATCH) + 0x10e464;
    u32 slot = rd32(hud + 0x24);
    dr_pass.hud = (int)slot + 1;
    /* 13bd60's single-player safe area and type sizes. Ask the original
     * layout routine to generate its textured quads at these coordinates. */
    u8 saved[0x214];
    memcpy(saved, xbp_ram(hud, sizeof saved), sizeof saved);
    wr32(count, 1);
    for (u32 i = 0; i < 4; ++i) {
        float size = (float)rd32(0x2ab270 + 4*(i & 1));
        dr_write_float(hud + 12 + i*4, size * dr_float(0x5635b4 + i*4) / dr_float(0x5635c4 + 4*(i & 1)));
    }
    wr32(hud + 0x20, 0);
    wr32(hud + 0x24, 0);
    dr_write_float(hud + 0x38, 8);
    dr_write_float(hud + 0x3c, 12);
    dr_write_float(hud + 0x40, 20);
    XbCpu layout = *c;
    layout.eax = hud;
    xbp_guest_call(&layout, 0xcc0e0, 0, NULL);
    orig(c);
    memcpy(xbp_ram(hud, sizeof saved), saved, sizeof saved);
    wr32(count, dr_pass.count);
    dr_pass.hud = 0;
}

static void dr_scene(XbCpu *c, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr; (void)ctx;
    u32 match = rd32(c->esp + 4), state = dr_match_state();
    u32 count = rd32(match + 0x10e464);
    if (!xbp_net_active() || match != rd32(DR_MATCH) || (rd32(DR_MODE) != 3 && rd32(DR_MODE) != 1) ||
        (state != 7 && state != 8 && state != 9 && state != 13 && state != 23) ||
        count < 2 || count > 4) {
        orig(c);
        return;
    }
    u32 seat = (u32)xbp_net_seat();
    dr_pass.local = seat < count ? seat : 0;
    u32 saved[4][8], cameras[4];
    for (u32 i = 0; i < count; ++i) {
        u32 box = 0x2ada10 + 0x4b0*i;
        u32 cam = cameras[i] = rd32(match + 0x10e454 + 4*i);
        if (dr_controller(i) == seat) dr_pass.local = i;
        memcpy(saved[i], xbp_ram(box, 24), 24);
        saved[i][6] = rd32(cam + 0x6c);
        saved[i][7] = rd32(cam + 0x70);
        /* Single-view branch of 13c5b0 and 158b10. */
        float aspect = rd8(0x26b7a4) & 1 ? 0.75f : 1.0f;
        dr_write_float(box, 640);
        dr_write_float(box + 4, 480);
        wr32(box + 8, 0);
        wr32(box + 12, 0);
        dr_write_float(box + 20, dr_float(box + 16) * 0.75f);
        dr_write_float(cam + 0x6c, dr_float(cam + 0x68) * tanf(rd32(0x2a78c0) ? 0.52359878f : 0.87266463f));
        dr_write_float(cam + 0x70, aspect * 0.75f);
    }
    static int announced;
    if (!announced) {
        port_log("deathrow: fullscreen local view seat=%u camera=%u\n", seat, dr_pass.local);
        announced = 1;
    }
    dr_pass.count = count;
    dr_pass.index = c->esp - 12; /* EBP+6c, incremented after each 3D pass */
    xbp_local.hide_draw = dr_hidden;
    orig(c);
    xbp_local.hide_draw = NULL;
    dr_pass.count = 0;
    for (u32 i = 0; i < count; ++i) {
        memcpy(xbp_ram(0x2ada10 + 0x4b0*i, 24), saved[i], 24);
        wr32(cameras[i] + 0x6c, saved[i][6]);
        wr32(cameras[i] + 0x70, saved[i][7]);
    }
}

static void dr_view_stop(void)
{
    xbp_hook_remove(DR_VIEW);
    xbp_local.hide_draw = NULL;
    memset(&dr_pass, 0, sizeof dr_pass);
}

/* 163440 constructs the left and right planes through the origin and
 * two points on the far edge. Move just those points outwards. Online
 * use the same conservative 16:9 bounds on both peers, including 4:3
 * and 16:10 clients. The GPU still uses the local display aspect. */
static void dr_plane(XbCpu *c, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr; (void)ctx;
    u32 site = rd32(c->esp);
    if (site != 0x16359d && site != 0x163645) { orig(c); return; }
    float scale = xbp_net_active() ? 4.0f / 3.0f : xbp_d3d_scene_widen();
    if (scale <= 1) { orig(c); return; }
    u32 a = c->eax, b = c->esi, x = rd32(a), y = rd32(b);
    dr_write_float(a, dr_float(a) * scale);
    dr_write_float(b, dr_float(b) * scale);
    orig(c);
    wr32(a, x);
    wr32(b, y);
}

static int dr_view_start(void)
{
    if (strcmp(xbp_disc_digest, MODULE_XBE)) return 0;
    if (xbp_hook_add(DR_VIEW, 0x162e30, NULL, NULL, dr_plane, NULL) &&
        xbp_hook_add(DR_VIEW, 0x137af0, NULL, NULL, dr_scene, NULL) &&
        xbp_hook_add(DR_VIEW, 0xca1b0, NULL, NULL, dr_one_hud, NULL)) return 1;
    dr_view_stop();
    return 0;
}
