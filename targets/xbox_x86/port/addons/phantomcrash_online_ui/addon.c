/* Phantom Crash (Europe): online play inside the game's own screens. A fourth main-menu row, ONLINE, opens Host Room
 * over the open rooms, then a four-pilot lobby and the SYSTEM INFORMATION window over netplay_ui.h's native calls. Art, lettering and
 * sounds are the disc's. Offline, everything that reaches the guest is on the state tape; online it is the same on
 * every copy. */
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "base.h"
#include "console.h"
#include "host.h"
#include "present.h"
#include "scene_host.h"
#include "netplay_ui.h"
#include "np_discover.h"
#include "np_lobby.h"
#include "np_nat.h"
#include "np_probe.h"
#include "native_game.h"
#include "xbp_hook.h"
#include "xbp_local.h"
#include "xbp_net.h"
#include "xbp_rewind_internal.h"

#define PCO_OWNER 0x50434f55u
#define PCO_MENU 0x2c1ceu       /* the main menu's update task (scene 21) */
#define PCO_MENU_DRAW 0x2befcu  /* draws its three items from the positions below */
#define PCO_LIST 0xdf670u       /* a menu cursor: (pad, &cursor, first, count, flags, bank, entry) */
#define PCO_LIST_SITE 0x2c1fdu  /* the main menu's own call of it */
#define PCO_PADS 0xdfe40u       /* how many controllers are connected */
#define PCO_PADS_GATE 0x2c236u  /* VS MODE's two-controller test on confirm */
#define PCO_PADS_GREY 0x2bf25u  /* and the one that greys its button */
#define PCO_SOUND 0xde8d0u      /* (bank, entry, parameters): Media/sound/sys.bin is bank 0 */
#define PCO_POSITIONS 0x1f9474u /* float x, y of each main menu item */
#define PCO_GAME_ID "xbox-phantom-crash"
#define PCO_LOBBY_URL NP_LOBBY_DEFAULT_URL
#define PCO_DIRS (HOST_PAD_UP | HOST_PAD_DOWN | HOST_PAD_LEFT | HOST_PAD_RIGHT)

enum { PCO_CLOSED, PCO_BROWSE, PCO_SETUP, PCO_LOBBY, PCO_KEYS, PCO_MESSAGE };
enum { PCO_KEY_JOIN, PCO_KEY_ANSWER, PCO_KEY_FRIENDS };
enum { PCO_PUBLIC, PCO_FRIENDS, PCO_LAN };
enum { PCO_ACTIONS = 1 }; /* the online screen's first row: HOST ROOM */
enum { PCO_SFX_CURSOR = 3, PCO_SFX_ADJUST = 4, PCO_SFX_CONFIRM = 5, PCO_SFX_CANCEL = 8, PCO_SFX_PAGE = 9,
       PCO_SFX_WINDOW = 12, PCO_SFX_SLIDE = 44 };

/* What one offline tick gives the guest: taped, so a replay makes the same calls and writes. */
typedef struct PcoTape { u32 sfx, row, hold; } PcoTape;

/* The screens' own state: local, never in the guest or a save state. */
static struct {
    int screen, row, scroll, ready, yes, back; /* ready: the ARE YOU READY popup; back: where a message returns to */
    u32 held, consumed;
    int seats;
    int online, entering, released, saw_menu;
    u32 entry_ticks, gone_ticks;
    int purpose, key;
    char text[96];
    int visibility, delay, pad, port;
    char friends[65], name[33], join_id[17], join_to[96], lobby[256];
    char message[180];
    u64 opened_at, copied_until;
    u32 menu_frame, menu_data;
    int row_on, hold; /* the taped tick's flags, read by the guest hooks */
} pco;

static int pco_menu_up(void) { return pco.menu_data && xbp_frame_number() - pco.menu_frame <= 1u; }
static u32 pco_cursor(void) { return pco_menu_up() ? rd32(pco.menu_data + 8) : 0u; }

#include "assets.h"
#include "draw.h"
#include "rooms.h"
#include "flow.h"
#include "screens.h"
#include "bays.h"

static void pco_sound(XbCpu *cpu, u32 entry)
{
    if (!entry || !cpu || xbp_net_active()) return;
    XbCpu call = *cpu;
    u32 args[3] = {0, entry, 0};
    xbp_guest_call(&call, PCO_SOUND, 3, args);
}

/* Online, every copy restarts from boot. The host's seat presses through the title and main menu to VS MODE; the
 * presses go on the wire as its own, so every copy sees the same. Any press of the player's own ends it. */
static void pco_online_input(HostPad *pad)
{
    if (!pco.online) {
        pco_close();
        pco.online = pco.entering = 1;
        pco.entry_ticks = pco.gone_ticks = 0;
        pco.released = pco.saw_menu = 0;
    }
    pco.row_on = pco.hold = 0;
    if (!pco.entering) return;
    int menu = pco_menu_up();
    if (menu) pco.saw_menu = 1, pco.gone_ticks = 0;
    else if (pco.saw_menu) pco.gone_ticks++;
    if (pco.gone_ticks > 30u || ++pco.entry_ticks > 60u * 90u) {
        pco.entering = 0; /* VS MODE is open, or give up */
        return;
    }
    if (xbp_net_seat() != 0) return;
    if (!pad->buttons) pco.released = 1;
    else if (pco.released) {
        pco.entering = 0;
        return;
    } else return; /* the press that started the match is still held */
    if (pco.entry_ticks % 30u >= 4u) return;
    if (menu) pad->buttons |= pco_cursor() == 1u ? HOST_PAD_A : HOST_PAD_DOWN;
    else if (!pco.saw_menu) pad->buttons |= HOST_PAD_START;
}

static void pco_screen_input(XbCpu *cpu, HostPad *pad, s8 motion[2])
{
    (void)motion;
    if (!cpu) {
        pco_online_input(pad);
        return;
    }
    PcoTape tape = {0};
    if (!xbp_state_loading) tape = pco_menu_input(pad);
    xbp_state_event(&tape, sizeof tape);
    pco.row_on = (int)tape.row;
    pco.hold = (int)tape.hold;
    pco_sound(cpu, tape.sfx);
}

/* The menu task's own data: +4 its idle timer, +8 the cursor. The timer must not run out under our screens. */
static void pco_menu_task(XbCpu *cpu, u32 addr, void *ctx)
{
    (void)addr, (void)ctx;
    pco.menu_data = rd32(rd32(cpu->esp + 4) + 0x10) + 4u;
    pco.menu_frame = xbp_frame_number();
    if (pco.hold) wr32(pco.menu_data + 4, rd32(pco.menu_data + 4) + 1u);
}

/* Four rows do not fit above the copyright line at the game's own spacing: three move up while ONLINE is there. */
static void pco_menu_positions(XbCpu *cpu, u32 addr, void *ctx)
{
    static const f32 ours[3] = {278, 309, 340}, theirs[3] = {292, 325, 358};
    (void)cpu, (void)addr, (void)ctx;
    for (u32 i = 0; i < 3; i++) {
        u32 bits;
        memcpy(&bits, pco.row_on ? &ours[i] : &theirs[i], 4);
        wr32(PCO_POSITIONS + i * 8u + 4u, bits);
    }
}

static void pco_menu_list(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr, (void)ctx;
    if (rd32(cpu->esp) == PCO_LIST_SITE) {
        if (pco.row_on) wr32(cpu->esp + 16, 4);
        else if (rd32(rd32(cpu->esp + 8)) > 2u) wr32(rd32(cpu->esp + 8), 0);
    }
    orig(cpu);
}

/* A match has a player in every seat it needs, whatever this computer has plugged in. */
static void pco_menu_pads(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr, (void)ctx;
    u32 site = rd32(cpu->esp);
    orig(cpu);
    if (xbp_net_active() && (site == PCO_PADS_GATE || site == PCO_PADS_GREY) && cpu->eax < 2u) cpu->eax = 2;
}

/* The base calls this on a state load and a restart. A held room cannot survive one; a lost room's reason does. */
static void pco_reset(void)
{
    if (np_native_holding()) np_native_leave(), np_lobby_leave();
    pco_close();
    pco.menu_data = 0;
    pco.row_on = pco.hold = 0;
}

static void pco_stop(void)
{
    xbp_hook_remove(PCO_OWNER);
    if (pco_menu_up()) { /* switched off on the main menu: three rows again, as the game has them */
        pco.row_on = 0;
        pco_menu_positions(NULL, 0, NULL);
        if (rd32(pco.menu_data + 8) > 2u) wr32(pco.menu_data + 8, 0);
    }
    np_native_leave();
    np_lobby_leave();
    np_lobby_flush(500);
    pco_close();
    pco.online = pco.entering = pco.row_on = pco.hold = 0;
    xbp_local.screen_input = NULL;
    xbp_local.screen_overlay = NULL;
    pco_gpu_release();
    pco_unload();
}

#include "view.h"

static int pco_start(void)
{
    if (strcmp(xbp_disc_digest, MODULE_XBE) || xbp_local.screen_input || xbp_local.screen_overlay) return 0;
    static const u32 hud[] = {0x4faad, 0x503b9, 0x51499, 0x5218b};
    for (unsigned i = 0; i < _countof(hud); ++i) {
        if (xbp_hook_add(PCO_OWNER, hud[i], NULL, NULL, pco_hud, NULL)) continue;
        xbp_hook_remove(PCO_OWNER);
        return 0;
    }
    if (!xbp_hook_add(PCO_OWNER, 0x4ea74, NULL, NULL, pco_widgets, NULL) ||
        !xbp_hook_add(PCO_OWNER, 0xb20d0, NULL, pco_layout, NULL, NULL) ||
        !xbp_hook_add(PCO_OWNER, 0xb7cc0, NULL, NULL, pco_scene, NULL) ||
        !xbp_hook_add(PCO_OWNER, PCO_MENU, pco_menu_task, NULL, NULL, NULL) ||
        !xbp_hook_add(PCO_OWNER, PCO_MENU_DRAW, pco_menu_positions, NULL, NULL, NULL) ||
        !xbp_hook_add(PCO_OWNER, PCO_LIST, NULL, NULL, pco_menu_list, NULL) ||
        !xbp_hook_add(PCO_OWNER, PCO_PADS, NULL, NULL, pco_menu_pads, NULL)) {
        xbp_hook_remove(PCO_OWNER);
        return 0;
    }
    xbp_local.screen_input = pco_screen_input;
    xbp_local.screen_overlay = pco_overlay;
    return 1;
}

static const PortAddon phantomcrash_online_ui = {
    "phantomcrash_online_ui", "Online play in the game's menus", "Host or join a VS match from the main menu", "Game",
    1, PORT_ADDON_NETPLAY, NULL, pco_start, pco_stop, pco_reset
};
