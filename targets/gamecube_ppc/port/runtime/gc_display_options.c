/* The console owns the quality choices. The base owns all add-on switches,
 * settings storage, menu dispatch and the aspect-constrained frame. */
#include <stdlib.h>
#include <string.h>
#include "gc_gx_display.h"
#include "port_addon.h"
#include "host.h"
#include "gc_display_options.h"

enum { WIDE_OWNER = 0x47435753 };
typedef struct Size { u32 scale, w, h; } Size;
static Size size = {2, 0, 0};
static u32 samples = 4;
static int available = 1, forced_off, hires, msaa;
static int explicit_wide;
int gc_display_available(void) { return available && !forced_off; }
int console_widens(void) { return !forced_off; }

static void update(void)
{
    gx_display_size(hires ? size.scale : 1, size.w, size.h, msaa ? samples : 1);
}

static int hires_on(void) { hires = 1; update(); return 1; }
static int msaa_on(void) { msaa = 1; update(); return 1; }
static int wide_on(void) { return gx_projection_add(WIDE_OWNER, gx_hor_plus, NULL); }
static void hires_off(void) { hires = 0; update(); }
static void msaa_off(void) { msaa = 0; update(); }
static void wide_off(void) { gx_display_remove(WIDE_OWNER); }

static PortAddon hires_addon = {
    "gc_hires_efb", "High resolution EFB", "Enable the selected internal display resolution", "Display",
    0, PORT_ADDON_LIVE, gc_display_available, hires_on, hires_off, NULL
};
static PortAddon msaa_addon = {
    "gc_msaa", "Enable MSAA", "Smooth polygon edges at the selected sample count", "Display",
    0, PORT_ADDON_LIVE, gc_display_available, msaa_on, msaa_off, NULL
};
static const PortAddon wide_addon = {
    "gc_widescreen", "Hor+ widescreen", "Widen perspective views and keep 2D menus centred", "Display",
    1, PORT_ADDON_LIVE, gc_display_available, wide_on, wide_off, NULL
};

int gc_display_register(void)
{
    return port_addon_register(&hires_addon) && port_addon_register(&msaa_addon) && port_addon_register(&wide_addon);
}

void gc_display_allow(int on, int shots)
{
    available = on;
    /* The registry normally suppresses defaults in scripted runs. An explicit
     * wide screenshot also supports older game supplements requesting Hor+. */
    if (on && shots && !explicit_wide && g_gfx.aspect_set && (g_gfx.aspect == 0 || g_gfx.aspect > 4.0f / 3.0f))
        port_addons_option("--addon", "gc_widescreen");
}

static u32 factor(const char *v)
{
    if (!v || *v < '1' || *v > '4' || (v[1] && ((v[1] != 'x' && v[1] != 'X') || v[2]))) return 0;
    return (u32)(*v - '0');
}

static int resolution(const char *v, Size *out)
{
    Size value = {factor(v), 0, 0};
    if (!v) return 0;
    if (!value.scale && strcmp(v, "auto")) {
        char *end;
        if (*v < '0' || *v > '9') return 0;
        value.w = strtoul(v, &end, 10);
        if ((*end != 'x' && *end != 'X') || end[1] < '0' || end[1] > '9') return 0;
        value.h = strtoul(end + 1, &end, 10);
        if (*end || !value.w || !value.h || value.w > 16384 || value.h > 16384) return 0;
    }
    *out = value;
    return 1;
}

static int aspect(const char *v)
{
    return v && gfx_set_aspect(!strcmp(v, "auto") ? "fit" : v);
}

static int invalid(const char *arg, const char *expected, int saved)
{
    fprintf(stderr, "%s expects %s\n", arg, expected);
    return saved ? 2 : -1;
}

int gc_display_option(const char *arg, const char *v, int saved)
{
    if (!strcmp(arg, "--addons") && v && !strcmp(v, "off")) forced_off = 1;
    if (!strcmp(arg, "--addon") && v && (!strcmp(v, "gc_widescreen") || !strcmp(v, "gc_widescreen=on") || !strcmp(v, "gc_widescreen=off")))
        explicit_wide = 1;
    if (!strcmp(arg, "--aspect") || !strcmp(arg, "--aspect-ratio"))
        return aspect(v) ? 2 : invalid(arg, "auto or W:H", saved);

    PortAddon *addon;
    int on;
    if (!strcmp(arg, "--internal-res") || !strcmp(arg, "--efb-scale")) {
        Size next;
        if (!resolution(v, &next)) return invalid(arg, "auto, 1x to 4x or WxH", saved);
        addon = &hires_addon;
        on = next.scale != 1;
        if (on) size = next;
    } else if (!strcmp(arg, "--msaa")) {
        u32 n = factor(v);
        if (!n || n == 3) return invalid(arg, "1x, 2x or 4x", saved);
        addon = &msaa_addon;
        on = n != 1;
        if (on) samples = n;
    } else return port_addons_option(arg, v);

    /* Saved quality supplies the default. A saved independent checkbox can
     * disable that quality without forgetting it, regardless of line order. */
    if (saved) {
        addon->default_on = on;
        return 2;
    }
    char value[48];
    sprintf_s(value, sizeof value, "%s=%s", addon->name, on ? "on" : "off");
    return port_addons_option("--addon", value);
}

static const char *const ratios[] = {"auto", "4:3", "16:9", "16:10", "21:9", "32:9", "Custom..."};
static const char *const sizes[] = {"auto", "1x", "2x", "3x", "4x", "1920x1080", "2560x1440", "3840x2160", "Custom..."};
static const char *const counts[] = {"1x", "2x", "4x"};

/* Use the registry's setter so the visible check and the queued, recorded
 * guest-thread toggle stay in sync with the selected value. */
static void select_addon(const char *setting, int on)
{
    unsigned n;
    const PortMenuItem *items = port_addons_menu(&n);
    for (unsigned i = 0; i < n; ++i) {
        if (strcmp(items[i].setting, setting)) continue;
        items[i].set(on);
        port_setting_set(setting, on ? "on" : "off");
        break;
    }
}

static void choose_aspect(int i)
{
    char value[64];
    const char *v = ratios[i];
    if (i == _countof(ratios) - 1) {
        strcpy_s(value, sizeof value, gfx_aspect_text());
        if (!gc_display_prompt(1, value)) return;
        v = value;
    }
    if (aspect(v)) {
        port_setting_set("aspect", v);
        select_addon("addon.gc_widescreen", 1);
    }
}

static void choose_size(int i)
{
    char value[64];
    const char *v = sizes[i];
    if (i == _countof(sizes) - 1) {
        sprintf_s(value, sizeof value, "%ux%u", size.w ? size.w : g_gfx.out_w, size.h ? size.h : g_gfx.out_h);
        if (!gc_display_prompt(0, value)) return;
        v = value;
    }
    Size next;
    if (!resolution(v, &next)) return;
    if (next.scale != 1) size = next;
    select_addon("addon.gc_hires_efb", next.scale != 1);
    port_setting_set("internal-res", v);
    update();
}

static void choose_msaa(int i)
{
    if (i) samples = factor(counts[i]);
    select_addon("addon.gc_msaa", i != 0);
    port_setting_set("msaa", counts[i]);
    update();
}

int gc_display_valid(int ratio, const char *v)
{
    f32 parsed;
    Size next;
    return ratio ? (!strcmp(v, "auto") || gfx_aspect_parse(v, &parsed)) : resolution(v, &next);
}

const PortMenuItem *console_menu_extra(unsigned *count)
{
    static const PortMenuItem items[] = {
        {"Display", "Aspect ratio", PORT_MENU_SUBMENU, "aspect", NULL, choose_aspect, ratios, NULL, _countof(ratios), gc_display_available, 0},
        {"Display", "Internal resolution", PORT_MENU_SUBMENU, "internal-res", NULL, choose_size, sizes, NULL, _countof(sizes), gc_display_available, 0},
        {"Display", "MSAA", PORT_MENU_SUBMENU, "msaa", NULL, choose_msaa, counts, NULL, _countof(counts), gc_display_available, 0}
    };
    *count = _countof(items);
    return items;
}
