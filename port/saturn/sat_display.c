/* The base supplies the registry, settings, recorded picks and the aspect-constrained
 * frame. Keep Saturn render sizes independent of the guest's framebuffers. */
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "sat_display.h"
#include "present.h"
#include "host.h"
#include "session.h"
#include "sat_vdp.h"

SatDisplay sat_display = {{0}, {0}, 0, 0, 1};
static char aspect[64] = "fit";
static int locked, explicit_aspect, explicit_res, want_aspect, want_res;
int sat_addons_retail(void) { return locked; }
static int available(void) { return !locked && !session_replaying(); }

static int aspect_on(void)
{
    return sat_display.enabled = gfx_set_aspect(aspect);
}

static void aspect_off(void)
{
    sat_display.enabled = 0;
    gfx_set_aspect("4:3");
}

static int resolution_on(void) { return sat_display.resolution = 1; }
static void resolution_off(void) { sat_display.resolution = 0; sat_display_release(); }

static const PortAddon display = {
    "saturn_display", "Saturn widescreen", "Extend supported scenes and keep the 4:3 screen centred",
    "Display", 1, PORT_ADDON_LIVE, NULL, aspect_on, aspect_off, NULL
};
static PortAddon resolution = {
    "saturn_resolution", "Resolution override", "Scale VDP1 GPU targets and the presented image",
    "Display", 0, PORT_ADDON_LIVE, NULL, resolution_on, resolution_off, NULL
};

int sat_display_register(void)
{
    return port_addon_register(&display) && port_addon_register(&resolution);
}

static int parse_size(const char *v, SatSize *out)
{
    SatSize s = {0};
    if (!v || !*v) return 0;
    if (*v >= '1' && *v <= '4' && (v[1] == 'x' || v[1] == 'X') && !v[2]) s.scale = (u32)(*v - '0');
    else if (strcmp(v, "auto")) {
        char *end;
        if (*v < '0' || *v > '9') return 0;
        s.w = strtoul(v, &end, 10);
        if ((*end != 'x' && *end != 'X') || end[1] < '0' || end[1] > '9') return 0;
        s.h = strtoul(end + 1, &end, 10);
        if (*end || s.w < 64 || s.h < 48 || s.w > 16384 || s.h > 16384) return 0;
    }
    *out = s;
    return 1;
}

int sat_display_valid(int kind, const char *value)
{
    SatSize s;
    f32 r;
    if (!value || strlen(value) >= sizeof aspect) return 0;
    if (kind != 1) return parse_size(value, &s);
    return !strcmp(value, "auto") || (gfx_aspect_parse(value, &r) && isfinite(r));
}

static int named(const char *v, const char *name)
{
    size_t n = strlen(name);
    return v && !strncmp(v, name, n) && (!v[n] || v[n] == '=');
}

int sat_display_option(const char *arg, const char *v, int saved)
{
    if (SAT_G(addon_option) && v && SAT_G(addon_option)(arg, v, saved)) return 2;
    if (!strncmp(arg, "--lockstep", 10)) locked = 1;
    if (!strcmp(arg, "--addons") && v && !strcmp(v, "off")) locked = 1;
    if (!strcmp(arg, "--addon")) {
        explicit_aspect |= named(v, display.name);
        explicit_res |= named(v, resolution.name);
    }
    if (!strcmp(arg, "--widescreen") && v) {
        arg = "--aspect";
        v = !strcmp(v, "off") ? "4:3" : "fit";
    }
    if (!strcmp(arg, "--aspect")) {
        if (!sat_display_valid(1, v)) goto invalid;
        strcpy_s(aspect, sizeof aspect, !strcmp(v, "auto") ? "fit" : v);
        if (!saved) want_aspect = 1;
        return 2;
    }
    if (!strcmp(arg, "--internal-res") || !strcmp(arg, "--output-res")) {
        if (!parse_size(v, !strcmp(arg, "--internal-res") ? &sat_display.internal : &sat_display.output)) goto invalid;
    } else if (!strcmp(arg, "--scaling")) {
        if (!v || (strcmp(v, "integer") && strcmp(v, "sharp-bilinear"))) goto invalid;
        sat_display.sharp = !strcmp(v, "sharp-bilinear");
    } else return port_addons_option(arg, v);
    if (saved) resolution.default_on = 1;
    else want_res = 1;
    return 2;
invalid:
    fprintf(stderr, "Invalid %s %s\n", arg, v ? v : "(missing)");
    return saved ? 2 : -1;
}

void sat_display_start(int play, int check)
{
    if (locked) {
        /* The pre-registry kit normally enables these presentation features
         * in play. Keep headless baselines and explicit guest scripts intact. */
        sat_inb_on = 0;
        port_options_option("--clear-text", "off");
    }
    /* Scripted checks normally start with no features. A migrated title may
     * explicitly exercise a registry entry, or replay its recorded choices. */
    if (SAT_G(addon_defaults)) SAT_G(addon_defaults)();
    locked |= check && !SAT_G(addon_defaults);
    if (locked) port_addons_option("--addons", "off");
    if (want_aspect && !explicit_aspect) port_addons_option("--addon", display.name);
    if (want_res && !explicit_res) port_addons_option("--addon", resolution.name);
    port_addons_init(play);
    if (!sat_display.enabled) g_gfx.aspect_set = 0;
    SatSize s = sat_display.output;
    if (sat_display.resolution && (s.w || s.scale)) {
        char text[32];
        if (s.scale) s.w = port_console.native_w * s.scale, s.h = port_console.native_h * s.scale;
        snprintf(text, sizeof text, "%ux%u", s.w, s.h);
        if (g_gfx.headless) gfx_option("--size", text);
        else host_window_option("--window", text);
    }
    port_log("addons: active %08x, display %d, resolution %d\n", port_addons_active_mask(), sat_display.enabled, sat_display.resolution);
}

/* Dimensions of the 4:3 screen, excluding any extra world drawn beside it. */
int sat_display_target(u32 sw, u32 h, u32 *tw, u32 *th)
{
    SatSize s = sat_display.internal;
    if (!sat_display.resolution) return 0;
    if (s.scale) *tw = sw * s.scale, *th = h * s.scale;
    else {
        GfxFrameShape frame;
        u32 r[4];
        if (!s.w) s.w = g_gfx.out_w, s.h = g_gfx.out_h;
        if (!s.w || !s.h) return 0;
        gfx_frame_shape(s.w, s.h, gfx_aspect(), &frame);
        gfx_screen_rect(frame.w, frame.h, frame.wide_k, frame.tall_k, r);
        *tw = r[2], *th = r[3];
    }
    return *tw && *th;
}

static const char *const ratios[] = {"auto", "4:3", "16:9", "16:10", "21:9", "32:9", "Custom..."};
static const char *const sizes[] = {"auto", "1x", "2x", "3x", "4x", "1920x1080", "2560x1440", "3840x2160", "Custom..."};
static const char *const filters[] = {"integer", "sharp-bilinear"};

static void enable(const char *key)
{
    unsigned n;
    const PortMenuItem *items = port_addons_menu(&n);
    for (unsigned i = 0; i < n; ++i) {
        if (strcmp(items[i].setting, key)) continue;
        if (!items[i].get()) items[i].set(1);
        port_setting_set(key, "on");
        break;
    }
}

static void choose(int kind, const char *v)
{
    char buf[64];
    if (!strcmp(v, "Custom...")) {
        if (kind == 1) strcpy_s(buf, sizeof buf, gfx_aspect_text());
        else snprintf(buf, sizeof buf, "%ux%u", g_gfx.out_w, g_gfx.out_h);
        if (!sat_display_prompt(kind, buf)) return;
        v = buf;
    }
    if (kind == 1) {
        strcpy_s(aspect, sizeof aspect, !strcmp(v, "auto") ? "fit" : v);
        if (sat_display.enabled) gfx_set_aspect(aspect);
        enable("addon.saturn_display");
        port_setting_set("aspect", v);
    } else {
        if (!kind) parse_size(v, &sat_display.internal);
        enable("addon.saturn_resolution");
        port_setting_set(kind ? "output-res" : "internal-res", v);
    }
}

static void internal_pick(int i) { choose(0, sizes[i]); }
static void aspect_pick(int i) { choose(1, ratios[i]); }
static void output_pick(int i) { choose(2, sizes[i]); }
static int filter_get(void) { return sat_display.sharp; }
static void filter_set(int i) { sat_display_release(); sat_display.sharp = i; enable("addon.saturn_resolution"); }

void sat_display_menu(PortMenuItem *menu, unsigned *count)
{
    static const PortMenuItem items[] = {
        {"Display", "Aspect ratio", PORT_MENU_SUBMENU, "aspect", NULL, aspect_pick, ratios, NULL, _countof(ratios), available, 0},
        {"Display", "Internal resolution", PORT_MENU_SUBMENU, "internal-res", NULL, internal_pick, sizes, NULL, _countof(sizes), available, 0},
        {"Display", "Output resolution (next start)", PORT_MENU_SUBMENU, "output-res", NULL, output_pick, sizes, NULL, _countof(sizes), available, 0},
        {"Display", "Scaling", PORT_MENU_CHOICE, "scaling", filter_get, filter_set, filters, filters, _countof(filters), available, 0}
    };
    memcpy(menu + *count, items, sizeof items);
    *count += _countof(items);
}
