/* Deathrow PAL v2. The controls, commands, prompts and peer display are
 * independent choices. All presentation and input stay in the shared host. */
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "native_game.h"
#include "present.h"
#include "session.h"
#include "xbp_display.h"
#include "xbp_hook.h"
#include "xbp_local.h"
#include "xbp_net.h"
#include "xbp_rewind_internal.h"

#define DR_DESKTOP 0x44524454u
#define DR_TOOLS 0x4452544cu
#define DR_PAGES 0x44525047u
#define DR_MODE 0x56547cu
#define DR_MATCH 0x2a7ae8u

static struct {
    u32 page, page_at, cheats, until, pause_target, pause_deadline;
    u32 menu_object, page_users, shortcut, next_edge, deadline;
    int level, trace;
    float dx, dy;
    const char *notice;
} desktop;

#include "tools.h"
#include "input.h"
#include "prompts.h"
#include "view.h"

static int dr_compatible(void)
{
    return !strcmp(xbp_disc_digest, MODULE_XBE) &&
           (!xbp_local.input || xbp_local.input == dr_input) &&
           (!xbp_local.overlay || xbp_local.overlay == dr_overlay);
}

static int dr_watch_pages(void)
{
    if (!desktop.page_users && !xbp_hook_add(DR_PAGES, 0x4da90, dr_page, NULL, NULL, NULL)) return 0;
    desktop.page_users++;
    return 1;
}

static void dr_unwatch_pages(void)
{
    if (--desktop.page_users) return;
    xbp_hook_remove(DR_PAGES);
    desktop.page = 0;
    xbp_local.input = NULL;
}

static int dr_desktop_start(void)
{
    if (!dr_compatible() || !dr_watch_pages()) return 0;
    if (!xbp_hook_add(DR_DESKTOP, 0xb2d10, dr_turn, NULL, NULL, NULL)) {
        dr_unwatch_pages();
        return 0;
    }
    size_t length;
    char value[8];
    desktop.trace = !getenv_s(&length, value, sizeof value, "DP_DEATHROW_TRACE") && length == 2 && *value == '1';
    xbp_local.input = dr_input;
    return 1;
}

static void dr_desktop_stop(void)
{
    pg_native_text(0);
    pg_native_mouse_mode(PG_MOUSE_LAYOUT);
    xbp_hook_remove(DR_DESKTOP);
    dr_unwatch_pages();
}

static int dr_tools_start(void)
{
    if (!dr_compatible() || xbp_local.menu || xbp_local.pick || !dr_watch_pages()) return 0;
    if (!xbp_hook_add(DR_TOOLS, 0x41890, dr_level, NULL, NULL, NULL)) {
        dr_unwatch_pages();
        return 0;
    }
    xbp_local.input = dr_input;
    xbp_local.menu = dr_commands;
    xbp_local.count = _countof(dr_commands);
    xbp_local.pick = dr_pick;
    xbp_local.overlay = dr_overlay;
    return 1;
}

static void dr_tools_stop(void)
{
    xbp_hook_remove(DR_TOOLS);
    xbp_local.menu = NULL;
    xbp_local.count = 0;
    xbp_local.pick = NULL;
    dr_unwatch_pages();
    desktop.shortcut = 0;
    if (!port_addon_enabled("deathrow_prompts")) xbp_local.overlay = NULL;
    dr_release_strip();
    desktop.level = 0;
    desktop.cheats = 0;
    desktop.notice = NULL;
}

static int dr_prompts_start(void)
{
    if (!dr_compatible()) return 0;
    xbp_local.overlay = dr_overlay;
    return 1;
}

static void dr_prompts_stop(void)
{
    if (!port_addon_enabled("deathrow_tools")) xbp_local.overlay = NULL;
    dr_release_strip();
}

static const PortAddon deathrow_desktop = {
    "deathrow_desktop", "Mouse and keyboard", "Aim, shoot, navigate and type names", "Input",
    1, PORT_ADDON_NETPLAY, NULL, dr_desktop_start, dr_desktop_stop, NULL
};
static const PortAddon deathrow_tools = {
    "deathrow_tools", "Cheats and level select", "Offline profile unlocks, HUD and next Single Match arena", "Game",
    1, 0, NULL, dr_tools_start, dr_tools_stop, NULL
};
static const PortAddon deathrow_prompts = {
    "deathrow_prompts", "Device button hints", "Show controls for the active device", "Game",
    1, PORT_ADDON_LIVE, NULL, dr_prompts_start, dr_prompts_stop, NULL
};
static const PortAddon deathrow_online_view = {
    "deathrow_online_view", "Fullscreen online view", "Focus the local camera and HUD in two-player Single Match", "Display",
    1, PORT_ADDON_LIVE, NULL, dr_view_start, dr_view_stop, NULL
};
