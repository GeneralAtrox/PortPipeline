/* Game-thread device state. Match by instance ID so hotplug preserves the surviving players. */
#include "play_hitch.h"
#include <string.h>
#include "console.h"
#include "host.h"
#include "input_priv.h"
#if __has_include("port_config.h")
#include "port_config.h" /* game.json pads */
#endif
#ifndef PORT_PADS
#define PORT_PADS HOST_GAME_PADS
#endif

HostDevice g_dev[MAX_DEVICES];
int g_dev_n;
int g_pads_max; /* --pads N (input.c); 0: the game's own count, port_game_max_pads */
/* The players a game reads when --pads does not say: game.json pads, unless the game defines port_game_max_pads
 * (port_addon.h), as an add-on that adds players does to read fewer while it is off. */
int port_game_max_pads_default(void) { return PORT_PADS; }
#if defined(_M_IX86)
#pragma comment(linker, "/alternatename:_port_game_max_pads=_port_game_max_pads_default")
#else
#pragma comment(linker, "/alternatename:port_game_max_pads=port_game_max_pads_default")
#endif
static int g_rumble = 1; /* --rumble on|off, and the host's menu */

void input_set_rumble(int on) { g_rumble = on; }

int input_rumble(void) { return g_rumble; }

void input_scan_devices(int pads_max)
{
    PollDeviceSnap snap[MAX_DEVICES];
    int n = input_poll_snapshot(snap);
    HostDevice old[MAX_DEVICES];
    memcpy(old, g_dev, (size_t)g_dev_n * sizeof *old);
    for (int i = 0; i < n; ++i) {
        HostDevice device = {.player = pads_max == 1 ? 0 : NO_PLAYER};
        for (int k = 0; k < g_dev_n; ++k)
            if (old[k].sample.id == snap[i].id) { device = old[k]; break; }
        g_dev[i] = device;
        g_dev[i].sample = snap[i];
        g_dev[i].pad = snap[i].mapped ? &g_dev[i].sample.type : NULL;
    }
    g_dev_n = n;
}

int input_device_count(void) { return g_dev_n; }

const char *input_device_desc(int i) { return i >= 0 && i < g_dev_n ? g_dev[i].sample.desc : ""; }

void host_pad_rumble(u32 player, u32 strength, u32 ms)
{
    u64 start = hitch_begin();
    if (!g_rumble) strength = 0;
    if (strength > 0xffffu) strength = 0xffffu;
    for (int i = 0; i < g_dev_n; i++)
        if (g_dev[i].player == (int)player)
            input_poll_rumble(g_dev[i].sample.id, (Uint16)strength, strength ? ms : 0u);
    hitch_input_end(HI_RUMBLE, start);
    hitch_input_done(start);
}

/* Which of the modern buttons (HOST_PAD_MODERN bits) the controllers of player `player` (0..7) have: a gamepad's by what SDL
 * reports (the right stick as its two axes), the keyboard's E and R (player 1, in a live run). A raw joystick without a
 * gamepad mapping has none. */
u32 port_pad_ex_present(int player)
{
    if (player < 0 || player >= HOST_PADS || !input_live() || !input_sdl_ready()) return 0u;
    u32 have = player ? 0 : HOST_PAD_LB | HOST_PAD_RB;
    for (int i = 0; i < g_dev_n; i++)
        if (g_dev[i].player == player) have |= g_dev[i].sample.have;
    return have;
}
