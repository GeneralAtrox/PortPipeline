/* Deathrow PAL v2. Only the host's ordinary pad edges cross the network. */
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "present.h"
#include "host.h"
#include "native_game.h"
#include "netplay_ui.h"
#include "np_lobby.h"
#include "np_match.h"
#include "np_probe.h"
#include "xbp_hook.h"
#include "xbp_local.h"
#include "xbp_net.h"
#include "xbp_rewind_internal.h"

#define DRO_OWNER 0x44524f55u
#include "rooms.h"
#include "assets.h"
#include "draw.h"
#include "screens.h"

static void dro_sound(XbCpu *cpu, u32 page, int cue)
{
    if (cue < 0 || !page || xbp_net_active()) return;
    XbCpu call = *cpu;
    call.edx = rd32(page + 0x184);
    call.esi = (u32)cue;
    if (call.edx) xbp_guest_call(&call, 0x51a20, 0, NULL);
}

static void dro_link(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr, (void)orig, (void)ctx;
    u8 up = 0;
    if (!xbp_net_active()) {
        up = (u8)(np_live_available() || np_ui_menu_shot());
        xbp_state_event(&up, 1);
    }
    cpu->eax = up ? 5 : 0;
    cpu->esp += 4;
}

/* 12b90 has already copied MAIN_MENU_NETWORK into an owning 28-byte
 * string. Move that temporary into the return slot, retaining its allocation
 * even for languages where the translated label would be shorter than Online. */
static void dro_label(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr, (void)ctx;
    u32 site = rd32(cpu->esp), key = cpu->esp + 12;
    if ((site == 0x428e7 || site == 0x426bb) && !xbp_net_active() &&
        rd32(key + 20) == 17 && !memcmp(xbp_ram(rd32(key + 16), 18), xbp_ram(0x25a388, 18), 18)) {
        u32 dest = rd32(cpu->esp + 8);
        memcpy(xbp_ram(dest, 28), xbp_ram(key, 28), 28);
        memcpy(xbp_ram(rd32(dest + 16), 7), "Online", 7);
        wr32(dest + 20, 6);
        cpu->eax = dest;
        cpu->esp += 40;
    } else orig(cpu);
}

static void dro_menu(XbCpu *cpu, u32 addr, void *ctx)
{
    (void)addr, (void)ctx;
    dro.page = cpu->ecx;
    dro.menu_frame = xbp_frame_number();
}

static void dro_confirm(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr, (void)ctx;
    u32 page = cpu->ecx, event = rd32(cpu->esp + 4), cmd = rd32(event);
    if (!xbp_net_active() && rd32(event + 12) && !rd32(page + 0x200) &&
        rd32(page + 0x240) && rd32(page + 0x244) == 3 && (cmd == 4 || cmd == 10)) {
        if (!xbp_state_loading) {
            dro.page = page;
            dro.open = xbp_local.modal = 1;
            dro.released = 0;
            dro.held = HOST_PAD_A | HOST_PAD_START;
        }
        dro_sound(cpu, page, 2);
        cpu->esp += 8;
    } else orig(cpu);
}

/* Same first-profile sequence as check_deathrow_room. Once the wheel
 * appears, drive its actual selection, then hand back at Choose View. */
static void dro_drive(HostPad *pad)
{
    if (dro.staged) {
        dro_close();
        dro.boot = 1;
        dro.ticks = dro.next = dro.page = 0;
        dro.saw_menu = 0;
    }
    if (!dro.boot) return;
    u32 t = ++dro.ticks;
    int menu = dro.page && xbp_frame_number() - dro.menu_frame <= 2;
    if (menu) dro.saw_menu = 1;
    if ((dro.saw_menu && !menu) || t > 1800) {
        dro.boot = 0;
        return;
    }
    *pad = (HostPad){0};
    if (xbp_net_seat() != 0) return;
    if (menu && t >= 660) {
        if (t < dro.next) return;
        if (rd32(dro.page + 0x200)) {
            pad->buttons = t % 48 < 24 ? HOST_PAD_RIGHT : HOST_PAD_A;
            dro.next = t + 24;
            return;
        }
        u32 row = rd32(dro.page + 0x244);
        pad->buttons = row == 1 ? HOST_PAD_A : row ? HOST_PAD_UP : HOST_PAD_DOWN;
        dro.next = t + (row == 1 ? 50 : 40);
    } else if (t >= 20 && t <= 283 && t % 20 < 4) pad->buttons = HOST_PAD_START;
    else if (t == 360) pad->buttons = HOST_PAD_LEFT;
    else if (t == 390 || t == 391) pad->buttons = HOST_PAD_A;
    else if (t == 470 || t == 471) pad->buttons = HOST_PAD_START;
    else if (t == 550) pad->buttons = HOST_PAD_DOWN;
    else if (t == 590) pad->buttons = HOST_PAD_RIGHT;
    else if (t == 620 || (t >= 700 && t % 50 < 2)) pad->buttons = HOST_PAD_A;
}

static void dro_input(XbCpu *cpu, HostPad *pad, s8 motion[2])
{
    if (!cpu) {
        dro_drive(pad);
        if (dro.boot && motion) motion[0] = motion[1] = 0;
        return;
    }
    dro.boot = 0;
    struct { u32 page; int cue; } tape = {0, -1};
    if (!xbp_state_loading && dro.open) {
        tape.page = dro.page;
        tape.cue = dro_step(*pad);
        *pad = (HostPad){0};
    }
    xbp_state_event(&tape, sizeof tape);
    dro_sound(cpu, tape.page, tape.cue);
}

static void dro_reset(void)
{
    if (dro.staged && np_native_holding()) np_native_leave();
    dro_close();
    dro.page = dro.boot = 0;
}

static void dro_stop(void)
{
    xbp_hook_remove(DRO_OWNER);
    dro_reset();
    np_lobby_flush(500);
    xbp_local.screen_input = NULL;
    xbp_local.screen_overlay = NULL;
    dro_gpu_release();
}

static int dro_start(void)
{
    if (strcmp(xbp_disc_digest, MODULE_XBE) || xbp_local.screen_input || xbp_local.screen_overlay) return 0;
    if (!xbp_hook_add(DRO_OWNER, 0x192342, NULL, NULL, dro_link, NULL) ||
        !xbp_hook_add(DRO_OWNER, 0x11da10, NULL, NULL, dro_label, NULL) ||
        !xbp_hook_add(DRO_OWNER, 0x42360, dro_menu, NULL, NULL, NULL) ||
        !xbp_hook_add(DRO_OWNER, 0x42d10, NULL, NULL, dro_confirm, NULL)) {
        xbp_hook_remove(DRO_OWNER);
        return 0;
    }
    xbp_local.screen_input = dro_input;
    xbp_local.screen_overlay = dro_overlay;
    return 1;
}

static const PortAddon deathrow_online_ui = {
    "deathrow_online_ui", "Online UI", "Host or join a public Blitz room from the wheel", "Game",
    1, PORT_ADDON_LIVE | PORT_ADDON_UI, NULL, dro_start, dro_stop, dro_reset
};
