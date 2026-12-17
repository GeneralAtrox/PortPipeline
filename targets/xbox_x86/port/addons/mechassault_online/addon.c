#include <string.h>
#include "view.h"
#include "room.h"
#include "panel.h"
#include "match.h"
#include "bots.h"

#define MA_MENU_OWNER 0x4d414d55u

static void ma_input(XbCpu *offline, HostPad *pad, s8 motion[2])
{
    (void)motion;
    if (offline) ma_ui.pad = *pad;
#ifdef MA_COOP_OWNER
    else ma_flush();
#endif
}

static void ma_multi_open(XbCpu *c, u32 fn, XbpOrigFn orig, void *ctx)
{
    (void)fn; (void)ctx;
    u32 menu = c->ecx;
    orig(c);
    /* 848B4 resolves Local, Link and Live controls by ID 100, 200 and
     * 300. Only Local can still dispatch to the retail multiplayer code. */
    for (u32 off = 0x128; off <= 0x12c; off += 4) {
        u32 node = rd32(menu + off);
        if (node) wr32(node + 0x70, rd32(node + 0x70) & ~0x22u);
    }
    ma_ui.active = 1;
    ma_ui.match = 0;
    ma_ui.local = 0;
    ma_ui.previous[0] = HOST_PAD_A;
    ma_screen_set(MA_LOCAL);
    if (np_live_available()) np_match_digest(np_ui_config(), 1, ma_ui.digest);
}

static void ma_update(XbCpu *c, u32 fn, XbpOrigFn orig, void *ctx)
{
    (void)fn; (void)ctx;
    HostPad pads[HOST_PADS] = {0};
    pads[0] = ma_ui.pad;
    ma_ui.seats = xbp_net_active() ? xbp_net_pads(pads) : 1;
    u32 hit = ma_press(pads[0], 0);
    u32 local = rd32(c->ecx + 0x124);
    if (ma_ui.launched && xbp_net_active()) {
        ma_ui.active = 0;
    } else if (ma_ui.page == MA_LOCAL) {
        if (hit & (HOST_PAD_UP | HOST_PAD_DOWN)) ma_ui.local ^= 1;
        ma_ui.cursor = ma_ui.local;
        if (!(ma_ui.previous[0] & (HOST_PAD_UP | HOST_PAD_DOWN)) && !ma_ui.local) {
            orig(c);
            if (c->eax) {
                ma_ui.active = 0;
                port_log("MechAssault: retail multiplayer action=%x\n", c->eax);
            }
            return;
        }
        if (hit & HOST_PAD_B) {
            ma_ui.active = 0;
            c->esp += 4;
            c->eax = 2;
            return;
        }
        if (ma_ui.local && (hit & HOST_PAD_A)) ma_screen_set(MA_ONLINE);
    } else {
        if (ma_ui.page == MA_ONLINE) ma_browse();
        ma_service();
        for (unsigned i = 1; i < 4; ++i) {
            u32 other = ma_press(pads[i], i);
            if (ma_ui.page == MA_STAGING && (ma_ui.seats & (1u << i))) ma_adjust_player(i, other);
        }
        if (ma_ui.active) ma_navigate(hit);
    }
    /* Keep drawing the original form without letting GoGui dispatch its
     * Xbox Live command. This update is a no-argument thiscall. */
    XbCpu saved = *c;
    xbp_guest_call(c, 0x68e30, 0, NULL);
    *c = saved;
    c->esp += 4;
    c->eax = 0;
    if (ma_ui.launched && xbp_net_active()) {
        ma_ui.active = 0;
        ma_ui.launched = 0;
        if (ma_ui.setup.mode == MA_STORY) c->eax = rd32(0x383b80);
        else {
            ma_ui.match = 1;
            wr8(0x383b60, 1);
            c->eax = rd32(local + 0x90);
        }
    }
}

static void ma_main_update(XbCpu *c, u32 fn, XbpOrigFn orig, void *ctx)
{
    (void)fn; (void)ctx;
    int main = rd32(c->ecx) == 0x2f09d8;
    orig(c);
    if (main && ma_ui.launched && xbp_net_active()) {
        if (ma_ui.setup.mode == MA_STORY) {
            ma_restore_seed(c);
            ma_ui.launched = 0;
            c->eax = rd32(0x383b80);
        } else c->eax = 0xf11d36e6; /* Multiplayer, followed by the local roster */
    }
}

static void ma_online_stop(void)
{
    xbp_hook_remove(MA_MENU_OWNER);
    ma_discard_room();
    ma_panel_stop();
#ifdef MA_COOP_OWNER
    if (ma_ui.coop_owned) ma_coop_stop();
#endif
    xbp_local.screen_input = NULL;
    xbp_local.screen_overlay = NULL;
    ma_view_release();
}

static int ma_online_start(void)
{
    if (strcmp(MODULE_XBE, xbp_disc_digest) || !ma_view_install()) return 0;
    memset(&ma_ui, 0, sizeof ma_ui);
#ifdef MA_COOP_OWNER
    if (!port_addon_enabled("mechassault_coop_campaign")) {
        if (!ma_coop_start()) { ma_view_release(); return 0; }
        ma_ui.coop_owned = 1;
    }
#endif
    ma_ui.setup.players = 4;
    ma_ui.setup.skill = 1;
    np_match_name("MA", ma_ui.name, sizeof ma_ui.name);
    if (!xbp_hook_add(MA_MENU_OWNER, 0x1423b0, NULL, NULL, ma_drive, NULL) ||
        !xbp_hook_add(MA_MENU_OWNER, 0x91830, NULL, NULL, ma_setup_match, NULL) ||
        !xbp_hook_add(MA_MENU_OWNER, 0xa1280, NULL, NULL, ma_ready, NULL) ||
        !xbp_hook_add(MA_MENU_OWNER, 0x1ad130, ma_roster, NULL, NULL, NULL) ||
        !xbp_hook_add(MA_MENU_OWNER, 0x1b2cc0, NULL, NULL, ma_pilot, NULL) ||
        !xbp_hook_add(MA_MENU_OWNER, 0x84890, NULL, NULL, ma_multi_open, NULL) ||
        !xbp_hook_add(MA_MENU_OWNER, 0x849c0, NULL, NULL, ma_update, NULL) ||
        !xbp_hook_add(MA_MENU_OWNER, 0x84ad0, NULL, NULL, ma_main_update, NULL)) {
        ma_online_stop();
        return 0;
    }
    xbp_local.screen_input = ma_input;
    xbp_local.screen_overlay = ma_overlay;
    return 1;
}

static const PortAddon mechassault_online = {
    "mechassault_online", "Online multiplayer", "Host or join a room from Multiplayer",
    "Game", 1, PORT_ADDON_NETPLAY, NULL, ma_online_start, ma_online_stop, NULL
};
