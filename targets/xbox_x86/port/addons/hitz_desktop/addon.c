/* NHL Hitz 2003, European Xbox release. Input is applied before XInput is
 * packed. Only local, offline play can send native actions to the FE. */
#include <windows.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "host.h"
#include "present.h"
#include "netplay_ui.h"
#include "port_addon.h"
#include "native_game.h"
#include "xbp_d3d.h"
#include "xbp_hook.h"
#include "xbp_local.h"
#include "xbp_net.h"
#include "xbp_rewind_internal.h"

#define HITZ_CUSTOM 0x2bf398u
#define HITZ_MAIN 0x2c52c4u
#define HITZ_TEAMS 0x2c2598u
#define HITZ_INPUT 0x48494e50u
#define HITZ_PADS 0x48415044u
#define HITZ_WIDE 0x48574944u
#define HITZ_EXTRACT_FRUSTUM 0x37210u /* GC ExtractFrustum: five planes of W2V x V2S */
#define HITZ_CLIP_STATUS 0x36ce0u     /* GC GetClipStatus(Sphere *) against those planes */
#define HITZ_SKATER_CLIP 0x1b6861u    /* its return in the skater draw (GC drawHumanPlayerUpdateWorkers) */
#define HITZ_V2S 0x359720u            /* AresMatrixSystem projection; [0] is its x scale */
#define HITZ_PLANES 0x43e030u

#include "menus.h"
#include "typing.h"
#include "mods.h"

static u32 accept_at;
static int hover = -1;

#include "online.h"
#include "goalie.h"
#include "goalie_row.h"

static void hitz_overlay(void)
{
    hitz_online_draw();
    hitz_row_draw();
}

static void hitz_clear(void)
{
    accept_at = 0;
    hitz_request = 0;
    hover = -1;
    hitz_online_reset();
    hitz_row_reset();
    hitz_next_key(0);
    pg_native_mouse_mode(PG_MOUSE_LAYOUT);
}

static void hitz_input(XbCpu *cpu, HostPad *pad, s8 motion[2])
{
    (void)motion;
    if (!cpu) {
        hitz_clear();
        return;
    }
    int desktop = port_addon_enabled("hitz_desktop");
    u32 page = hitz_page(), type = page ? rd32(page) : 0;
    u32 field = desktop ? hitz_editor(page) : 0;
    struct { int row; unsigned key; int dim; } event = {-1, 0, 0};
    if (!xbp_state_loading) {
        int confirm = 0;
        if (desktop) {
            PgNativeMouse m = {0};
            /* These controllers remain resident underneath live gameplay. */
            int pointer = page && type != 0x2c22c0 && type != 0x2c97c4;
            pg_native_mouse_mode(pointer ? PG_MOUSE_POINTER : PG_MOUSE_LAYOUT);
            event.key = hitz_next_key(field);
            int mouse = pointer && pg_native_mouse(&m) && m.captured;
            if (hitz_online_input(type, pad, mouse ? &m : NULL)) mouse = 0;
            if (mouse) {
                if (hitz_row_click(page, &m)) {
                    /* the row's own click */
                } else if (field && field == hitz_grid && type == HITZ_CUSTOM && (m.pressed & 1))
                    event.key = hitz_cell(m.x, m.y);
                else pad->buttons |= hitz_pointer(type, m, &event.row, &confirm);
                if (type == HITZ_MAIN && (m.dx || m.dy)) {
                    int row = event.row;
                    if (!confirm && (hover == row || accept_at)) event.row = -1;
                    hover = row;
                }
                if (m.pressed || m.wheel)
                    port_log("hitz: pointer %.0f,%.0f click=%u wheel=%d\n", m.x, m.y, m.pressed, m.wheel);
            }
        }
        if (type != HITZ_MAIN) hover = -1;
        if (desktop) {
            hitz_row_pad(page, pad);
            event.dim = hitz_row_dim(page);
        }
        if (hitz_request) {
            hitz_online_reset();
            if (type == HITZ_MAIN) {
                event.row = hitz_request == 1 ? 5 : 0;
                confirm = 1;
                port_log("hitz: %s\n", hitz_levels[hitz_request - 1]);
            } else port_log("hitz: use practice and scrimmage from the main menu\n");
            hitz_request = 0;
        }
        if (type != HITZ_MAIN || pad->buttons || event.row >= 0) accept_at = 0;
        /* The FE updates focus after the set-row animation. An earlier A
         * can still launch the previously highlighted mode. */
        if (confirm) accept_at = xbp_frame_number() + 44;
        if (accept_at && xbp_frame_number() >= accept_at) {
            pad->buttons |= HOST_PAD_A;
            accept_at = 0;
        }
    } else hitz_clear();
    xbp_state_event(&event, sizeof event);
    hitz_row_highlight(cpu, page, event.dim);
    if (event.row >= 0 && !hitz_select(cpu, page, (unsigned)event.row)) accept_at = 0;
    if (event.key && field) {
        port_log("hitz: typed %02x at %u\n", event.key, xbp_frame_number());
        if (field == hitz_grid) hitz_grid_key(field, event.key, pad);
        else hitz_inline(cpu, field, event.key, pad);
    }
}

/* Hor+ widens the drawn view, but skaters are culled against planes taken from the 4:3 projection, so a skater
 * at an extended edge vanished. The planes are taken twice, the second time with the x scale narrowed by the Hor+
 * factor; only the skater test sees the wide set. The crowd and stadium tests keep the 4:3 planes: their drawing
 * draws from the game's random numbers, so widening them changes play (seen in a side-by-side run). */
static u32 wide_planes[20], narrow_planes[20];
static int wide_ready;
static void planes_copy(u32 *planes, int from_guest)
{
    for (u32 i = 0; i < 20; i++)
        if (from_guest) planes[i] = rd32(HITZ_PLANES + 4 * i);
        else wr32(HITZ_PLANES + 4 * i, planes[i]);
}

static void hitz_wide_frustum(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    u32 saved = rd32(HITZ_V2S), bits;
    float widen = xbp_d3d_scene_widen(), scale;
    XbCpu entry = *cpu, after;
    (void)addr, (void)ctx;
    orig(cpu);
    wide_ready = 0;
    if (widen <= 1) return;
    after = *cpu;
    planes_copy(narrow_planes, 1);
    memcpy(&scale, &saved, sizeof scale);
    scale /= widen;
    memcpy(&bits, &scale, sizeof bits);
    wr32(HITZ_V2S, bits);
    *cpu = entry; /* ExtractFrustum writes only the planes; run it again from the same entry */
    orig(cpu);
    *cpu = after;
    wr32(HITZ_V2S, saved);
    planes_copy(wide_planes, 1);
    planes_copy(narrow_planes, 0);
    wide_ready = 1;
}

static void hitz_wide_clip(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr, (void)ctx;
    if (!wide_ready || rd32(cpu->esp) != HITZ_SKATER_CLIP) {
        orig(cpu);
        return;
    }
    planes_copy(wide_planes, 0);
    orig(cpu);
    planes_copy(narrow_planes, 0);
}

static int hitz_compatible(void)
{
    return !strcmp(xbp_disc_digest, MODULE_XBE) && (!xbp_local.input || xbp_local.input == hitz_input);
}

static int hitz_start(void)
{
    if (!hitz_compatible() || xbp_local.overlay) return 0;
    if (!xbp_hook_add(HITZ_INPUT, 0x1234e0, hitz_keyboard, NULL, NULL, NULL) ||
        !xbp_hook_add(HITZ_INPUT, 0x1233e0, hitz_keyboard, NULL, NULL, NULL)) {
        xbp_hook_remove(HITZ_INPUT);
        return 0;
    }
    xbp_hook_add(HITZ_WIDE, HITZ_EXTRACT_FRUSTUM, NULL, NULL, hitz_wide_frustum, NULL);
    xbp_hook_add(HITZ_WIDE, HITZ_CLIP_STATUS, NULL, NULL, hitz_wide_clip, NULL);
    xbp_local.input = hitz_input;
    xbp_local.overlay = hitz_overlay;
    return 1;
}

static void hitz_stop(void)
{
    hitz_clear();
    hitz_grid = 0;
    xbp_local.overlay = NULL;
    hitz_online_release();
    hitz_row_release();
    xbp_hook_remove(HITZ_INPUT);
    xbp_hook_remove(HITZ_WIDE);
    wide_ready = 0;
    if (!port_addon_enabled("hitz_practice")) xbp_local.input = NULL;
}

static int hitz_practice_start(void)
{
    if (!hitz_compatible() || xbp_local.menu || xbp_local.pick) return 0;
    xbp_local.input = hitz_input;
    xbp_local.menu = hitz_menu;
    xbp_local.count = _countof(hitz_menu);
    xbp_local.pick = hitz_pick;
    return 1;
}

static void hitz_practice_stop(void)
{
    hitz_request = 0;
    accept_at = 0;
    xbp_local.menu = NULL;
    xbp_local.pick = NULL;
    xbp_local.count = 0;
    if (!port_addon_enabled("hitz_desktop")) xbp_local.input = NULL;
}

static int hitz_pads_start(void)
{
    return !strcmp(xbp_disc_digest, MODULE_XBE) && xbp_pads_add(HITZ_PADS);
}

static void hitz_pads_stop(void) { xbp_hook_remove(HITZ_PADS); }

static const PortAddon hitz_desktop = {
    "hitz_desktop", "Keyboard and menu pointer", "Type names and use the mouse in the front end", "Input",
    1, PORT_ADDON_LIVE, NULL, hitz_start, hitz_stop, hitz_clear
};
static const PortAddon hitz_local_pads = {
    "hitz_local_pads", "Local multiplayer", "Connect up to four local Xbox controller ports", "Input",
    1, 0, NULL, hitz_pads_start, hitz_pads_stop, NULL
};
static const PortAddon hitz_practice = {
    "hitz_practice", "Practice shortcuts", "Open Hockey School or Exhibition from the main menu", "Game",
    1, 0, NULL, hitz_practice_start, hitz_practice_stop, NULL
};
