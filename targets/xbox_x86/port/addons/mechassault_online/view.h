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
    u32 hud, child, pair, box[4], frame, submitted;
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
    u32 x = rd32(box), y = rd32(box + 4), w = rd32(box + 8), h = rd32(box + 12);
    u32 frame = xbp_frame_number();
    if (ma_screen.frame != frame) {
        ma_screen.frame = frame;
        ma_screen.submitted = 0;
    }
    ma_screen.hide = 0;
    xbp_local.hide_draw = ma_remote;
    if (w == 320 && (h == 480 || h == 240)) {
        ma_screen.split = h == 240 ? 4 : 2;
        u32 slot = x / 320 + 2 * (y / 240);
        /* The controller cameras of non-local pilots come after the
         * human cameras, all with the origin of seat zero. Simulate them
         * too, but submit only the first view for each human rectangle. */
        u32 bit = slot < 4 ? 1u << slot : 0;
        int duplicate = (ma_screen.submitted & bit) != 0;
        if (bit && !duplicate) ma_screen.box[slot] = box;
        ma_screen.hide = duplicate || (int)slot != xbp_net_seat();
        ma_screen.submitted |= bit;
        wr32(box, 0);
        wr32(box + 4, 0);
        wr32(box + 12, 480);
        wr32(box + 8, 640);
        orig(cpu);
        wr32(box, x);
        wr32(box + 4, y);
        wr32(box + 12, h);
        wr32(box + 8, w);
    } else {
        if (rd32(0x387cf8) - rd32(0x387cf4) < 8) ma_screen.split = 0;
        orig(cpu);
    }
}

/* D2B30 walks the active player vector in EBP. Each entry owns one
 * targeting overlay, centred at 160 or 480 in the two-seat layout. */
static void ma_target(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr; (void)ctx;
    if (!xbp_net_active() || !ma_screen.split || rd32(cpu->esp) != 0xd2ba2) { orig(cpu); return; }
    int seat = (int)((cpu->ebp - rd32(0x387cf4)) / 4);
    ma_screen.hide = seat != xbp_net_seat();
    u32 box = seat >= 0 && seat < 4 ? ma_screen.box[seat] : 0;
    int quad = ma_screen.split == 4 && box && rd32(box + 12) == 240;
    u32 y = quad ? rd32(box + 4) : 0;
    if (quad) { wr32(box + 4, 0); wr32(box + 12, 480); }
    ma_screen.offset = (seat & 1) ? -160.f : 160.f;
    orig(cpu);
    if (quad) { wr32(box + 4, y); wr32(box + 12, 240); }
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
    u32 list = rd32(0x387cf4), end = rd32(0x387cf8);
    if (!ma_screen.pair && ma_screen.split == 4 && (end - list == 12 || end - list == 16)) {
        /* Retail MultiHUD has two bindings. Visit the second pair on all peers
         * before the first, aliasing the final slot in a three-player room. */
        XbCpu saved = *cpu;
        u32 a = rd32(list), b = rd32(list + 4);
        wr32(list, rd32(list + 8));
        wr32(list + 4, rd32(end - 4));
        ma_screen.pair = 2;
        xbp_guest_call(cpu, addr, 1, &page);
        ma_screen.pair = 0;
        wr32(list, a);
        wr32(list + 4, b);
        *cpu = saved;
    }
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
    ma_screen.hide = i < 4 ? (int)(ma_screen.pair + (i & 1)) != xbp_net_seat() : ma_screen.pair != 0;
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
