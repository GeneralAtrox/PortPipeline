/* The host's gamepads and joysticks for input.c (split from it at the 400-line cap, no change in behaviour): SDL's
 * gamepad side, the open devices (opened at window start and in a worker on hotplug; each opened
 * is logged, one that will not open is logged once), rumble, and which modern buttons a player's controllers have.
 * Which player a device is, and reading it, stay in input.c. */
#include <stdio.h>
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
static SDL_JoystickID g_failed[MAX_DEVICES]; /* devices that would not open, logged once */
static int g_failed_n;
static SDL_AtomicInt g_sdl, g_changed, g_scan; /* scan: 0 idle, 1 worker owns batch, 2 ready */
static HostDevice g_batch[MAX_DEVICES];
static SDL_JoystickID g_known[MAX_DEVICES];
static int g_known_n, g_batch_n;
static int g_rumble = 1; /* --rumble on|off, and the host's menu */

void input_set_rumble(int on) { g_rumble = on; }

int input_rumble(void) { return g_rumble; }

int input_sdl_ready(void) { return SDL_GetAtomicInt(&g_sdl); }
/* Watch the queue so a modal event loop cannot swallow a reconnect. */
static bool SDLCALL hotplug(void *unused, SDL_Event *event)
{
    (void)unused;
    if (event->type == SDL_EVENT_JOYSTICK_ADDED) SDL_SetAtomicInt(&g_changed, 1);
    return true;
}

static int device_connected(const HostDevice *d)
{
    return d->pad ? SDL_GamepadConnected(d->pad) : SDL_JoystickConnected(d->joy);
}

static void open_device(SDL_JoystickID id)
{
    HostDevice *d = &g_batch[g_batch_n];
    const char *name = SDL_GetJoystickNameForID(id);
    d->id = id;
    d->joy = NULL;
    d->seen = d->live = 0;
    if ((d->pad = SDL_IsGamepad(id) ? SDL_OpenGamepad(id) : NULL) == NULL) d->joy = SDL_OpenJoystick(id);
    if (!d->pad && !d->joy) {
        if (g_failed_n < MAX_DEVICES) {
            g_failed[g_failed_n++] = id;
            port_log("input: cannot open \"%s\": %s\n", name ? name : "?", SDL_GetError());
        }
        return;
    }
    snprintf(d->desc, sizeof d->desc, "%s \"%s\" (%04x:%04x%s)",
             d->pad ? "gamepad" : "joystick with no gamepad mapping (generic layout)", name ? name : "?",
             SDL_GetJoystickVendorForID(id), SDL_GetJoystickProductForID(id),
             SDL_IsJoystickVirtual(id) ? ", virtual" : "");
    port_log("input: %s, device %u\n", d->desc, (unsigned)id);
    g_batch_n++;
}

/* Only the reader owns g_dev and player assignment. The worker sees a
 * snapshot of IDs and publishes all handles together, including failures.
 * Never wait for enumeration or open in host_pads_read. */
static int SDLCALL discover(void *unused)
{
    int n = 0;
    SDL_JoystickID *ids = SDL_GetJoysticks(&n);
    (void)unused;
    g_batch_n = 0;
    for (int i = 0; ids && i < n && g_known_n + g_batch_n < MAX_DEVICES; i++) {
        int known = 0;
        for (int k = 0; k < g_known_n; k++) known |= g_known[k] == ids[i];
        for (int k = 0; k < g_failed_n; k++) known |= g_failed[k] == ids[i];
        if (!known) open_device(ids[i]);
    }
    SDL_free(ids);
    SDL_SetAtomicInt(&g_scan, 2);
    return 0;
}

void input_devices_init(void)
{
    if (input_sdl_ready()) return;
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
        port_log("input: cannot start gamepads: %s\n", SDL_GetError());
        return;
    }
    pad_virtual_init();
    SDL_AddEventWatch(hotplug, NULL);
    discover(NULL); /* initial devices ready for the first read, even with a delayed window */
    SDL_SetAtomicInt(&g_sdl, 1);
}

void input_scan_devices(int pads_max)
{
    if (SDL_GetAtomicInt(&g_scan) == 2) {
        for (int i = 0; i < g_batch_n; ++i) {
            g_batch[i].player = pads_max == 1 ? 0 : NO_PLAYER;
            g_dev[g_dev_n++] = g_batch[i];
        }
        SDL_SetAtomicInt(&g_scan, 0);
    }
    for (int i = 0; i < g_dev_n;) {
        HostDevice *d = &g_dev[i];
        if (device_connected(d)) {
            i++;
            continue;
        }
        port_log("input: device %u disconnected\n", (unsigned)d->id);
        if (d->pad) SDL_CloseGamepad(d->pad);
        else SDL_CloseJoystick(d->joy);
        *d = g_dev[--g_dev_n];
        SDL_SetAtomicInt(&g_changed, 1);
    }
    if (SDL_GetAtomicInt(&g_scan) || !SDL_SetAtomicInt(&g_changed, 0)) return;
    g_known_n = g_dev_n;
    for (int i = 0; i < g_dev_n; ++i) g_known[i] = g_dev[i].id;
    SDL_SetAtomicInt(&g_scan, 1);
    SDL_Thread *worker = SDL_CreateThread(discover, "pad discovery", NULL);
    if (worker) SDL_DetachThread(worker);
    else {
        SDL_SetAtomicInt(&g_scan, 0);
        SDL_SetAtomicInt(&g_changed, 1);
    }
}

int input_device_count(void) { return g_dev_n; }

const char *input_device_desc(int i) { return i >= 0 && i < g_dev_n ? g_dev[i].desc : ""; }

void host_pad_rumble(u32 player, u32 strength, u32 ms)
{
    if (!g_rumble) strength = 0;
    if (strength > 0xffffu) strength = 0xffffu;
    for (int i = 0; i < g_dev_n; i++) {
        if (g_dev[i].player != (int)player) continue;
        if (g_dev[i].pad) SDL_RumbleGamepad(g_dev[i].pad, (Uint16)strength, (Uint16)strength, strength ? ms : 0u);
        else SDL_RumbleJoystick(g_dev[i].joy, (Uint16)strength, (Uint16)strength, strength ? ms : 0u);
    }
}

/* Which of the modern buttons (HOST_PAD_MODERN bits) the controllers of player `player` (0..7) have: a gamepad's by what SDL
 * reports (the right stick as its two axes), the keyboard's E and R (player 1, in a live run). A raw joystick without a
 * gamepad mapping has none. */
u32 port_pad_ex_present(int player)
{
    static const struct {
        SDL_GamepadButton button;
        u32 bit;
    } m[] = {{SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, HOST_PAD_LB}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, HOST_PAD_RB},
             {SDL_GAMEPAD_BUTTON_LEFT_STICK, HOST_PAD_L3},    {SDL_GAMEPAD_BUTTON_RIGHT_STICK, HOST_PAD_R3},
             {SDL_GAMEPAD_BUTTON_BACK, HOST_PAD_BACK},        {SDL_GAMEPAD_BUTTON_GUIDE, HOST_PAD_GUIDE}, {SDL_GAMEPAD_BUTTON_MISC1, HOST_PAD_SHARE}};
    u32 have = 0;
    if (player < 0 || player >= HOST_PADS || !input_live() || !input_sdl_ready()) return 0u;
    if (player == 0) have |= HOST_PAD_LB | HOST_PAD_RB;
    for (int i = 0; i < g_dev_n; i++) {
        if (g_dev[i].player != player || !g_dev[i].pad) continue;
        for (size_t k = 0; k < sizeof m / sizeof m[0]; k++)
            if (SDL_GamepadHasButton(g_dev[i].pad, m[k].button)) have |= m[k].bit;
        if (SDL_GamepadHasAxis(g_dev[i].pad, SDL_GAMEPAD_AXIS_RIGHTX) && SDL_GamepadHasAxis(g_dev[i].pad, SDL_GAMEPAD_AXIS_RIGHTY))
            have |= HOST_PAD_RS_UP | HOST_PAD_RS_DOWN | HOST_PAD_RS_LEFT | HOST_PAD_RS_RIGHT;
    }
    return have;
}
