/* Deathrow PAL v2. Both peers enter the retail Single Match setup from a clean boot. */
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

/* EU v2 dispatch at 1403d9. States 1 and 7 mount the archives needed
 * by the menu. Skip the intervening movie states and use the game's
 * auto-enter flag at 142edf, then its default profile at 1468f9. */
static void dro_frontend(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr, (void)ctx;
    u32 state = rd32(0x2a7b0c);
    if (xbp_net_active() && state == 1) {
        dro.boot = 1;
        orig(cpu);
        if (rd32(0x2a7b0c) == 2) {
            XbCpu call = *cpu;
            const u32 args[] = {8, 0, 0};
            call.eax = 0x252184;
            wr32(0x2a7af0, xbp_guest_call(&call, 0x158f50, 3, args));
            wr32(0x2a7b0c, 7);
        }
    } else if (dro.boot && state == 8) {
        u32 automatic = rd32(0x26ce38);
        wr32(0x26ce38, 1);
        wr32(0x56443c, 0);
        orig(cpu);
        wr32(0x26ce38, automatic);
    } else orig(cpu);
    if (dro.boot && state != rd32(0x2a7b0c)) port_log("deathrow: online state %u -> %u at frame %u\n", state, rd32(0x2a7b0c), xbp_frame_number());
}

/* Take the retail no-movie branch only for the opening logo and the
 * pre-match WMV. Decoding these on the simulation thread stalls both
 * peers. The guest still disposes the filename and takes its normal exit. */
static void dro_movie(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr, (void)ctx;
    u32 site = rd32(cpu->esp);
    if (!xbp_net_active() || (site != 0x14126d && site != 0x1359a2)) {
        orig(cpu);
        return;
    }
    u32 off = rd32(0x2a78c8);
    wr32(0x2a78c8, 1);
    orig(cpu);
    wr32(0x2a78c8, off);
}

static void dro_wait(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr, (void)ctx;
    u32 site = rd32(cpu->esp);
    /* End the legal screen delay and the timed tip (elapsed float
     * at caller ESP+18, before the sleep argument and return address). */
    if (dro.boot && site == 0x140e90) wr32(cpu->esp + 4, 0);
    if (dro.boot && site == 0x142580) wr32(cpu->esp + 0x20, 0x41200000);
    orig(cpu);
}

static void dro_menu(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx)
{
    (void)addr, (void)ctx;
    u32 page = cpu->ecx;
    orig(cpu);
    if (!dro.boot || !xbp_net_active()) return;
    /* Dispatch Single Match once through the menu command handler. Its
     * row-1 branch at 4304e initializes the teams and match options as
     * well as opening BlitzSportHardcorePage (Choose View). */
    XbCpu call = *cpu;
    /* The automatic private profile skips 7dea6. Populate the empty
     * playlist from the disc collection just as New Profile does. */
    u32 songs = 0x565c30;
    if (rd8(0x563599) && !rd32(songs + 0xf50) && rd32(songs + 0xf58))
        xbp_guest_call(&call, 0x64a90, 1, &songs);
    call = *cpu;
    u32 event = call.esp -= 16;
    wr32(event, 4);
    wr32(event + 4, 0);
    wr32(event + 8, 0);
    wr32(event + 12, 1);
    wr32(page + 0x244, 1);
    call.ecx = page;
    dro.boot = 0;
    xbp_guest_call(&call, 0x42d10, 1, &event);
    port_log("deathrow: online Single Match at frame %u, mode %u\n", xbp_frame_number(), rd32(0x56547c));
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

static void dro_input(XbCpu *cpu, HostPad *pad, s8 motion[2])
{
    if (!cpu) {
        if (dro.staged) dro_close();
        if (xbp_frame_number() % 120 == 0 && GetEnvironmentVariableA("DP_DEATHROW_TRACE", NULL, 0)) {
            u32 match = rd32(0x2a7ae8);
            u32 state = match && xbp_ram(match, 0x3c) ? rd32(match + 0x38) : 0;
            if (state && xbp_ram(state, 0xbc) && rd32(state + 0xb8) == 8) {
                float remaining;
                memcpy(&remaining, xbp_ram(state + 0x88, 4), 4);
                port_log("deathrow: frame=%u remaining_ms=%.1f\n", xbp_frame_number(), (double)remaining);
            }
        }
        if (dro.boot) {
            *pad = (HostPad){0};
            if (motion) motion[0] = motion[1] = 0;
        }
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

static void dro_decoder(XbCpu *cpu, u32 addr, void *ctx)
{
    (void)addr; (void)ctx;
    if (!xbp_trace_files()) return;
    const char *path = (const char *)xbp_ram(rd32(cpu->esp + 4), 128);
    if (path) port_log("deathrow: WMA decoder %.128s at %u\n", path, xbp_frame_number());
}

static int dro_start(void)
{
    if (strcmp(xbp_disc_digest, MODULE_XBE) || xbp_local.screen_input || xbp_local.screen_overlay) return 0;
    if (!xbp_hook_add(DRO_OWNER, 0x1d9d97, dro_decoder, NULL, NULL, NULL) ||
        !xbp_hook_add(DRO_OWNER, 0x192342, NULL, NULL, dro_link, NULL) ||
        !xbp_hook_add(DRO_OWNER, 0x11da10, NULL, NULL, dro_label, NULL) ||
        !xbp_hook_add(DRO_OWNER, 0x116ff0, NULL, NULL, dro_movie, NULL) ||
        !xbp_hook_add(DRO_OWNER, 0x18e382, NULL, NULL, dro_wait, NULL) ||
        !xbp_hook_add(DRO_OWNER, 0x140060, NULL, NULL, dro_frontend, NULL) ||
        !xbp_hook_add(DRO_OWNER, 0x42360, NULL, NULL, dro_menu, NULL) ||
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
    1, PORT_ADDON_NETPLAY, NULL, dro_start, dro_stop, dro_reset
};
