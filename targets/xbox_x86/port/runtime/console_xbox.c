/* The original Xbox kit's side of the port base (base/console.h): the identity, guest memory for the scene dump and the hooks
 * the base calls into the machine through. The rest of the machine is the other xbp_*.c files.
 *
 * Nearest existing: targets/gamecube_ppc/port/runtime/console_gc.c (the same interface for the GameCube kit; guest
 * memory here is little-endian, so the scene dump reads it in place). */
#include <windows.h>
#include <string.h>
#include <stdlib.h>
#include "xbp.h"
#include "xbp_display.h"
#include "console.h"
#include "region_guard.h"
#include "scene_json.h"
#include "scene_dump.h"
#include "present.h"
#include "port_addon.h"
#include "native_game.h"

const PortConsole port_console = {"xbox", "Xbox", xbp_game_name, "xbox kit 0", 640u, 480u, 60u,
                                  PORT_CONSOLE_FCAP | PORT_CONSOLE_SPEED | PORT_CONSOLE_STATE_REPLAY | PORT_CONSOLE_FPSCAP, 2u,
                                  "the kit has no fixed-clock replay yet"};
/* port_console_options: the generated tables.c defines it for a title with a tick_rate setting (xbp_rate.h); else the
 * base's empty table stands in (game_options.c). */

u32 port_vblank_count(void) { return xbp_frame_number(); }
int port_extra_drawing(void) { return 0; }

/* guest RAM is little-endian, as the host: handed over in place */
const u8 *console_guest_ptr(u32 addr, u32 size) { return size ? xbp_ram(addr, size) : NULL; }

void console_scene_extra(struct Json *j) { json_f(j, ",\n    \"frame\": {\"number\": %u}", xbp_frame_number()); }

void console_replay_args(struct Json *j, int after)
{
    if (after) return;
    scene_carry(j, "--iso", 1);
    scene_carry(j, "--disc", 1);
    scene_carry(j, "--image", 1);
    scene_carry(j, "--root", 1);
}

/* the frame is the base's own target (xbp_d3d_shot.c reads the same one) */
int console_capture_bmp(const char *path) { return pg_native_capture_bmp(path); }
int console_capture_rgb(u8 *rgb, u32 w, u32 h) { return gfx_capture_rgb(rgb, w, h); }

void console_view(PortView *v)
{
    memset(v, 0, sizeof *v);
    v->headless = g_gfx.headless;
    v->warp = g_gfx.warp;
    v->out_w = g_gfx.out_w;
    v->out_h = g_gfx.out_h;
    v->frame_w = g_gfx.frame_w;
    v->frame_h = g_gfx.frame_h;
    v->presented_fps = (float)gfx_presented_fps();
}

void console_watch(u32 word, u32 tick) { (void)word, (void)tick; }

int console_poke(u32 addr, u8 value)
{
    u8 *p = xbp_ram(addr, 1);
    if (!p) return 0;
    *p = value;
    return 1;
}

int console_lockstep_pad(HostPad *pad)
{
    (void)pad;
    return 0;
}
s32 console_lockstep_timer(s32 live) { return live; }
int console_lockstep_time(HostTime *t)
{
    (void)t;
    return 0;
}

void console_pads_changed(void) {}

/* The Xbox controller's buttons, each assignable (Input > Controls); the extra host buttons start unassigned */
static const PortAction k_actions[] = {{"A", "A"},     {"B", "B"},         {"X", "X"},         {"Y", "Y"},
                                       {"BLACK", "RB"}, {"WHITE", "LB"},    {"START", "START"}, {"BACK", "BACK"},
                                       {"L", "LT"},     {"R", "RT"},        {"UP", "UP"},       {"DOWN", "DOWN"},
                                       {"LEFT", "LEFT"}, {"RIGHT", "RIGHT"}, {"LS", "LS"},       {"RS", "RS"}};

const PortAction *console_actions(unsigned *count)
{
    *count = (unsigned)(sizeof k_actions / sizeof k_actions[0]);
    return k_actions;
}

int console_install(const char *image, const char *work, const char *assets)
{
    (void)image, (void)work, (void)assets;
    return -1;
}

extern const char xbp_expected_sha256[];

int xbp_verified_xbe(const char *iso, u8 **file, u32 *size)
{
    char detected[128], supported[128];
    XbpDiscEnt entry;
    *file = NULL;
    int code = xbp_disc_open(iso);
    if (code) return code;
    if (!xbp_disc_find("default.xbe", &entry) || entry.dir)
        return port_media_fail(5, "There is no default.xbe on %s.", iso);
    *file = xbp_disc_slurp("default.xbe", size);
    if (!*file) return port_media_fail(4, "Cannot read default.xbe from %s.", iso);
    if (!port_sha256_hex(*file, *size, xbp_disc_digest)) return port_media_fail(1, "Cannot hash default.xbe.");
    if (!strcmp(xbp_disc_digest, xbp_expected_sha256)) return 0;
    port_desc_xbe(*file, *size, detected, sizeof detected);
    snprintf(supported, sizeof supported, "title %s with XBE SHA-256 starting %.16s", xbp_game_id, xbp_expected_sha256);
    port_log("media: default.xbe SHA-256 %s\n", xbp_disc_digest);
    return port_media_mismatch(detected, supported);
}

int console_check_image(const char *image)
{
    u8 *file;
    u32 size;
    int code = xbp_verified_xbe(image, &file, &size);
    free(file);
    return code;
}

int console_present_option(const char *arg, const char *value)
{
    (void)arg, (void)value;
    return 0;
}
void console_present_over(void *back_buffer) { (void)back_buffer; }
void console_present_release(void) {}
/* A play run's frame follows the window (Fit) while Hor+ widescreen (xbp_display.c, on by default) is on: the scene
 * widens and 4:3 UI stays centred. Checks stay 4:3 (present_aspect.c: headless or fixed clock); a chosen shape wins. */
int console_widens(void) { return port_addon_enabled("xbox_widescreen"); }
void extra_set_interp(int on) { (void)on; }
int extra_interp(void) { return 0; }
/* Display > Frame-rate cap: the base's presenter holds it (--fps, the launcher passes 144; none chosen: 144); 0 uncapped.
 * A waiting Swap shows its picture again at this rate while F7 has the title on its original tick rate (xbp_rate_toggle.h). */
void cpu_present_set_fps(unsigned fps);
unsigned cpu_present_fps(void);
void extra_set_fps(unsigned fps) { cpu_present_set_fps(fps); }
unsigned extra_fps(void) { return cpu_present_fps(); }
