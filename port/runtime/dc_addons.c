/* The shared registry owns CLI precedence, menu persistence and replay marks.
 * Display requests may also opt a fixed-clock check into an enhanced frame. */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "gfx/gfx.h"
#include "dc_addons.h"
#include "mod_support.h"
#include "dc_vmu.h"
#include "dc_hook.h"
#include "dc_net.h"
#include "port_addon.h"
#include "audio_stems.h"
#include "native_game.h"
#include "host.h"
#include "../../targets/dreamcast_sh4/runtime/spawn_addons.h"

int dc_game_register(void);

static int explicit_display, requested;
static u32 width, height, samples = 1;
static double scale = 1.0;

/* Optional game-specific owner for widening the world. Resolution and
 * sampling are separate from game camera and culling support. */
const char dc_wide_default[] = "";
extern const char dc_wide_owner[];
#pragma comment(linker, "/alternatename:_dc_wide_owner=_dc_wide_default")

static int display_init(void) { return 1; }

int dc_addons_register(void)
{
    static const PortAddon display = {
        "dc_display", "Enhanced display", "Fit the world to the window, internal resolution and MSAA",
        "Display", 1, 0, NULL, display_init, NULL, NULL
    };
    return port_addon_register(&display) && MOD_REGISTER() && spawn_register() && dc_game_register();
}

static int size(const char *v)
{
    char *end;
    if (!v || *v < '0' || *v > '9') return 0;
    unsigned long w = strtoul(v, &end, 10);
    if ((*end != 'x' && *end != 'X') || end[1] < '0' || end[1] > '9') return 0;
    unsigned long h = strtoul(end + 1, &end, 10);
    if (*end || w < 1 || w > 16384 || h < 1 || h > 16384) return 0;
    width = (u32)w;
    height = (u32)h;
    return 1;
}

int dc_display_option(const char *arg, const char *v)
{
    if (!strcmp(arg, "--addon") && v && (!strcmp(v, "dc_display") || !strncmp(v, "dc_display=", 11)))
        explicit_display = 1;
    spawn_option(arg, v);
    if (!strcmp(arg, "--menu-pick")) return port_menu_pick_option(arg, v);
    if (!strcmp(arg, "--aspect")) {
        if (!v || !gfx_set_aspect(!strcmp(v, "auto") ? "fit" : v) || !isfinite(g_gfx.aspect)) goto bad;
    } else if (!strcmp(arg, "--internal-resolution")) {
        if (!size(v)) goto bad;
    } else if (!strcmp(arg, "--render-scale") || !strcmp(arg, "--internal-scale") || !strcmp(arg, "--resolution-scale")) {
        char *end;
        if (!v) goto bad;
        scale = strtod(v, &end);
        if (*end || !isfinite(scale) || scale <= 0 || scale > 256) goto bad;
        width = height = 0;
    } else if (!strcmp(arg, "--msaa")) {
        if (!v) goto bad;
        if (!strcmp(v, "off") || !strcmp(v, "0") || !strcmp(v, "1")) samples = 1;
        else if (!strcmp(v, "2") || !strcmp(v, "4") || !strcmp(v, "8")) samples = (u32)(v[0] - '0');
        else goto bad;
    } else {
        if (!strcmp(arg, "--widescreen") || !strcmp(arg, "--ssaa") || !strcmp(arg, "--aniso")) requested = 1;
        return 0;
    }
    requested = 1;
    return 2;
bad:
    fprintf(stderr, "Invalid %s %s\n", arg, v ? v : "");
    return -1;
}

int dc_addons_start(void)
{
    int play = !g_gfx.headless && !host_fixed_clock();
    if (requested && !explicit_display && (!play || input_scripted()))
        port_addons_option("--addon", "dc_display=on");
    port_addons_init(play);
    if (!spawn_apply()) return 0;
    if (spawn_retail) gfx_option("--texture-pack", "off");
    dc_vmu_profile();
    port_log("addons: mask %08x, %u hook bindings\n", port_addons_active_mask(), dc_hook_count());
    if (*dc_wide_owner && !port_addon_enabled(dc_wide_owner)) gfx_set_aspect("4:3");
    if (!port_addon_enabled("dc_display")) {
        g_gfx.aspect_set = 0;
        g_gfx.ssaa = g_gfx.aniso = 0;
    } else if (width || scale != 1.0 || samples > 1) {
        dc_draw_configure(width, height, scale, samples);
        g_gfx.ssaa = 0;
    }
    return 1;
}

u32 dc_pads_read(HostPad pad[HOST_PADS])
{
    int tag, index;
    u32 connected;
    if (dc_net_pads(pad, &connected)) return connected;
    connected = host_pads_read(pad);
    while (pg_native_menu_take(&tag, &index)) port_addons_pick(tag, index);
    return connected;
}

/* CRI applies volume in 0.1 dB. Keep the guest's own volume reads and fades
 * unchanged. A boost stops at the decoder's maximum output level. */
s32 dc_stem_volume(s32 volume, int stem)
{
    float gain = audio_stem_gain(stem);
    if (gain == 1.0f) return volume;
    if (!gain) return -960;
    double v = volume + 200.0 * log10(gain);
    return v <= -960 ? -960 : v >= 0 ? 0 : (s32)round(v);
}
