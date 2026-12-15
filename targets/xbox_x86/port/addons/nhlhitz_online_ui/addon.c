/* NHL Hitz 2003, European release: online play inside the game's own menus. An "online" button heads the main
 * menu's button stack; the screens over it run the room through netplay_ui.h's native calls while the menu
 * keeps moving behind them. Art and lettering come from the disc's Fe\fonts.cmn and Fe\images.cmn.
 * Offline, every menu sound goes on the state tape. Online, nothing here writes to the guest. */
#include <windows.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "base.h"
#include "host.h"
#include "present.h"
#include "scene_host.h"
#include "netplay_ui.h"
#include "np_discover.h"
#include "np_lobby.h"
#include "np_match.h"
#include "native_game.h"
#include "xbp_hook.h"
#include "xbp_local.h"
#include "xbp_net.h"
#include "xbp_rewind_internal.h"

#define HOU_MAIN 0x2c52c4u      /* the main menu's controller */
#define HOU_TEAMS 0x2c2598u     /* choose teams */
#define HOU_SOUND 0x164460u     /* the front end's sound event: stdcall (event, value) */
#define HOU_HASH 0x172650u      /* the FE name hash */
#define HOU_LICENSE 0x2c18d4u   /* "Go To License", bootcheck.fng's link after its checks */
#define HOU_LICENSE_AT 0x0d3791u
#define HOU_TITLE_LINK 0x3224ffdau /* the hash of "GO TO TITLE", bootcheck.fng's other link */
#define HOU_BOOT_OWNER 0x484F5542u

enum { HOU_CLOSED, HOU_ONLINE, HOU_LOBBY, HOU_MESSAGE };
#define HOU_GAME_ID "nhlhitz2003-xbox" /* the lobby lists this game's rooms under it */
enum {
    HOU_SFX_UP = 400, HOU_SFX_DOWN = 401, HOU_SFX_CONFIRM = 404, HOU_SFX_ERROR = 412, HOU_SFX_VALUE = 416,
    HOU_SFX_OPEN = 440, HOU_SFX_CLOSE = 441, HOU_SFX_KEY = 442, HOU_SFX_PICK = 443, HOU_SFX_DEL = 268
};
#define HOU_DIRS (HOST_PAD_UP | HOST_PAD_DOWN | HOST_PAD_LEFT | HOST_PAD_RIGHT)

/* The screens' own state: local, never in the guest, a save state or the tape. */
static struct {
    int screen, row, top, focused, button; /* button: the main menu is up, so Online is drawn */
    int home;                              /* the retail row the cursor was last on */
    u32 held, consumed;                /* pad edges, and presses kept from the game until released */
    int online, entering, released;
    u32 entry_ticks;
    int delay, pad, port, listed;
    NpMatchRoom rooms[NP_MATCH_ROOMS];
    int room_count;
    char message[180], join_id[17], join_to[96], name[16], on[96]; /* on: the highlighted room */
    u64 pop_at, notice_at, shown_at;
} hou;

static u32 hou_page(void)
{
    u32 manager = rd32(0x491200);
    if (!manager || !xbp_ram(manager, 8)) return 0;
    u32 head = rd32(manager + 4);
    if (!head || !xbp_ram(head, 8)) return 0;
    u32 tail = rd32(head + 4);
    if (!tail || tail == head || !xbp_ram(tail, 12)) return 0;
    u32 page = rd32(tail + 8);
    return page && xbp_ram(page, 0x104) ? page : 0;
}

#include "assets.h"
#include "draw.h"
static void hou_goto(int screen);
static void hou_settings(void);
#include "stack.h"
#include "lobby.h"
#include "screens.h"

/* The only guest call. Its event number is on the tape, so a replayed or rewound tick makes the same call. */
static void hou_sound(XbCpu *cpu, u32 event)
{
    if (!event || !cpu || xbp_net_active() || !rd32(0x313ed0)) return;
    XbCpu call = *cpu;
    u32 args[2] = {event, 0};
    xbp_guest_call(&call, HOU_SOUND, 2, args);
}

/* Online, every copy restarts from boot. The host's seat presses through the front end to choose teams; the presses
 * go on the wire as its own, so every copy sees the same. Any press of the player's own ends it. */
static void hou_online_input(HostPad *pad)
{
    if (!hou.online) {
        hou_close();
        hou.online = hou.entering = 1;
        hou.entry_ticks = 0;
        hou.released = 0;
    }
    if (!hou.entering) return;
    u32 page = hou_page();
    if ((page && rd32(page) == HOU_TEAMS) || ++hou.entry_ticks > 60u * 90u) {
        hou.entering = 0;
        return;
    }
    if (xbp_net_seat() != 0) return;
    if (!pad->buttons) hou.released = 1;
    else if (hou.released) {
        hou.entering = 0;
        return;
    } else return; /* the press that started the match is still held */
    if (hou.entry_ticks % 30u < 4u) pad->buttons |= (hou.entry_ticks / 30u & 1u) ? HOST_PAD_A : HOST_PAD_START;
}

static void hou_screen_input(XbCpu *cpu, HostPad *pad, s8 motion[2])
{
    (void)motion;
    if (!cpu) {
        hou_online_input(pad);
        return;
    }
    u32 page = hou_page();
    int row = page && rd32(page) == HOU_MAIN && hou_stacked() ? hou_lit_row(cpu, page) : -1;
    struct { u32 sfx, light; } event = {0, 0};
    if (!xbp_state_loading) event.sfx = hou_menu_input(pad, row, &event.light);
    xbp_state_event(&event, sizeof event);
    hou_light(cpu, event.light);
    hou_sound(cpu, event.sfx);
}

/* The base calls this on a state load and a restart. A held room cannot survive one; a lost room's reason does. */
static void hou_reset(void)
{
    if (np_native_holding()) np_native_leave(), hou_unlist();
    hou_close();
}

static int hou_start(void)
{
    if (strcmp(xbp_disc_digest, MODULE_XBE) || xbp_local.screen_input || xbp_local.screen_overlay) return 0;
    if (!xbp_hook_add(HOU_OWNER, HOU_FNG, hou_fng, NULL, NULL, NULL)) return 0;
    xbp_local.screen_input = hou_screen_input;
    xbp_local.screen_overlay = hou_overlay;
    return 1;
}

static void hou_stop(void)
{
    xbp_hook_remove(HOU_OWNER);
    np_native_leave();
    hou_unlist();
    np_lobby_flush(500); /* quitting while listed: the room goes now, not when the lobby times it out */
    hou_close();
    hou.online = hou.entering = 0;
    xbp_local.screen_input = NULL;
    xbp_local.screen_overlay = NULL;
    hou_gpu_release();
    hou_unload();
}

/* Online only: bootcheck.fng takes its own "go to title" link in place of the license screen. */
static void hou_boot_link(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr, (void)ctx;
    int skip = xbp_net_active() && rd32(cpu->esp) == HOU_LICENSE_AT && rd32(cpu->esp + 4) == HOU_LICENSE;
    orig(cpu);
    if (skip) cpu->eax = HOU_TITLE_LINK;
}

static int hou_boot_start(void)
{
    return !strcmp(xbp_disc_digest, MODULE_XBE) &&
           xbp_hook_add(HOU_BOOT_OWNER, HOU_HASH, NULL, NULL, hou_boot_link, NULL);
}

static void hou_boot_stop(void) { xbp_hook_remove(HOU_BOOT_OWNER); }

static const PortAddon nhlhitz_online_ui = {
    "nhlhitz_online_ui", "Online play in the game's menus", "Host or join a match from the main menu", "Game",
    1, PORT_ADDON_LIVE, NULL, hou_start, hou_stop, hou_reset
};
static const PortAddon nhlhitz_fast_boot = {
    "nhlhitz_fast_boot", "Online fast boot", "Skip the license screen when an online match restarts the game", "Game",
    0, PORT_ADDON_NETPLAY, NULL, hou_boot_start, hou_boot_stop, NULL
};
