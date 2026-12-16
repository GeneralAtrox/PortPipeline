#ifndef MA_ONLINE_VIEW_H
#define MA_ONLINE_VIEW_H
#include "xbp.h"
#include "xbp_hook.h"
/* Online peers run the complete camera and HUD loops in the same order.
 * Only host submission knows which controller is local. */
#include "xbp_net.h"
#include "xbp_local.h"
#include "xbp_d3d.h"

static struct {
    int split, hide;
    float offset;
    u32 hud, child;
} ma_screen;

static int ma_remote(float *offset_x)
{
    if (!xbp_net_active() || g_xd.rt != g_xd.backbuffer) return 0;
    if (offset_x) *offset_x = ma_screen.offset;
    return ma_screen.hide;
}

static void ma_view(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr; (void)ctx;
    u32 cam = cpu->ecx, box = cam + 0x94;
    if (!xbp_net_active() || !rd8(cam + 8)) { orig(cpu); return; }
    u32 x = rd32(box), w = rd32(box + 8), h = rd32(box + 12);
    ma_screen.hide = 0;
    xbp_local.hide_draw = ma_remote;
    if (w == 320 && h == 480) {
        ma_screen.split = 1;
        ma_screen.hide = (int)(x / 320) != xbp_net_seat();
        wr32(box, 0);
        wr32(box + 8, 640);
        orig(cpu);
        wr32(box, x);
        wr32(box + 8, w);
    } else {
        if (rd32(0x387cf8) - rd32(0x387cf4) != 8) ma_screen.split = 0;
        orig(cpu);
    }
}

/* D2B30 walks the active player vector in EBP. Each entry owns one
 * targeting overlay, centred at 160 or 480 in the two-seat layout. */
static void ma_target(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr; (void)ctx;
    if (!xbp_net_active() || !ma_screen.split || rd32(cpu->esp) != 0xd2ba2) { orig(cpu); return; }
    int seat = cpu->ebp != rd32(0x387cf4);
    ma_screen.hide = seat != xbp_net_seat();
    ma_screen.offset = seat ? -160.f : 160.f;
    orig(cpu);
    ma_screen.hide = 0;
    ma_screen.offset = 0;
}

/* Restrict the tree walk to the HUD page selected by 839B0. Tutorial
 * cards, subtitles and menus share the same GUI traversal. */
static void ma_page(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr; (void)ctx;
    u32 page = rd32(cpu->esp + 4);
    if (!xbp_net_active() || !ma_screen.split || page != rd32(cpu->ecx + 0x58)) { orig(cpu); return; }
    ma_screen.hud = page;
    ma_screen.child = 0;
    orig(cpu);
    ma_screen.hud = 0;
}

static void ma_widget(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr; (void)ctx;
    u32 page = ma_screen.hud;
    if (!page || rd32(cpu->esp) != 0x22a0c || rd32(cpu->esp + 8) != page) { orig(cpu); return; }
    /* MultiHUD groups the two status panels followed by the two radars.
     * Its safe area has a 32px inset, so the anchors are 288px apart. */
    u32 i = ma_screen.child++;
    ma_screen.hud = 0;
    ma_screen.hide = i < 4 && (int)(i & 1) != xbp_net_seat();
    ma_screen.offset = i == 0 ? 288.f : i == 3 ? -288.f : 0.f;
    orig(cpu);
    ma_screen.offset = 0;
    ma_screen.hide = 0;
    ma_screen.hud = page;
}

/* The campaign and retail online add-ons can be selected independently. */
#define MA_VIEW_OWNER 0x4d415657u
static unsigned ma_view_users;

static int ma_view_install(void)
{
    if (ma_view_users ||
        (xbp_hook_add(MA_VIEW_OWNER, 0x390f0, NULL, NULL, ma_view, NULL) &&
         xbp_hook_add(MA_VIEW_OWNER, 0x186c80, NULL, NULL, ma_target, NULL) &&
         xbp_hook_add(MA_VIEW_OWNER, 0x86570, NULL, NULL, ma_page, NULL) &&
         xbp_hook_add(MA_VIEW_OWNER, 0x229c0, NULL, NULL, ma_widget, NULL))) {
        ++ma_view_users;
        return 1;
    }
    xbp_hook_remove(MA_VIEW_OWNER);
    return 0;
}

static void ma_view_release(void)
{
    if (!ma_view_users || --ma_view_users) return;
    xbp_hook_remove(MA_VIEW_OWNER);
    xbp_local.hide_draw = NULL;
    memset(&ma_screen, 0, sizeof ma_screen);
}
#endif
