/* Menu and command line share the same settings words. Like the guest's device,
 * the target allocation and the EEPROM setting are chosen once at start-up. */
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "xbp_display.h"
#include "present.h"
#include "port_addon.h"
#include "xbp_local.h"

XbpLocal xbp_local;

void xbp_local_overlay(void)
{
    if (xbp_local.overlay) xbp_local.overlay();
    if (xbp_local.screen_overlay) xbp_local.screen_overlay();
}

XbpDisplay xbp_display;
static const char *const resolutions[] = {
    "auto", "1x", "2x", "3x", "4x", "1280x720", "1920x1080", "2560x1440", "3840x2160"
};
static const char *const samples[] = {"1x", "2x", "4x"};
static const char *const aspects[] = {"auto", "4:3", "16:9", "16:10", "21:9", "32:9"};
static const char *const aspect_labels[] = {"Fit window", "4:3", "16:9", "16:10", "21:9", "32:9"};
#define LENGTH(a) (sizeof(a) / sizeof((a)[0]))

static int find_word(const char *value, const char *const *words, unsigned count)
{
    for (unsigned i = 0; i < count; i++) if (!strcmp(value, words[i])) return (int)i;
    return -1;
}

/* Parse without accepting signs, trailing text, zero, or overflowing an integer. */
static u32 dimension(const char **p)
{
    u32 n = 0;
    while (**p >= '0' && **p <= '9') {
        n = n * 10u + (unsigned)(**p - '0');
        (*p)++;
        if (n > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION) return 0;
    }
    return n;
}

static int res_index = 1, ms_index, native_index;
static int resolution(const char *value)
{
    int i = find_word(value, resolutions, LENGTH(resolutions));
    u32 w = 0, h = 0;
    if (i < 0 || i > 4) {
        const char *p = value;
        w = dimension(&p);
        if (!w || (*p != 'x' && *p != 'X')) return 0;
        p++;
        h = dimension(&p);
        if (!h || *p) return 0;
    }
    res_index = i;
    xbp_display.width = w;
    xbp_display.height = h;
    xbp_display.scale = i >= 1 && i <= 4 ? (u32)i : 0;
    return 1;
}

int xbp_display_option(const char *key, const char *value)
{
    const char *addon;
    /* Raster convention for reference comparisons, independent of enhancements. */
    if (!strcmp(key, "--xbox-pixel-center")) {
        if (!value || (strcmp(value, "integer") && strcmp(value, "half"))) goto invalid;
        xbp_display.integer_centers = !strcmp(value, "integer");
        return 2;
    }
    if (!strcmp(key, "--internal-res")) {
        if (!value || !resolution(value)) goto invalid;
        addon = "xbox_render";
    } else if (!strcmp(key, "--msaa")) {
        if (!value || (ms_index = find_word(value, samples, LENGTH(samples))) < 0) goto invalid;
        xbp_display.samples = 1u << ms_index;
        addon = "xbox_render";
    } else if (!strcmp(key, "--xbox-native-wide")) {
        if (!value || (strcmp(value, "on") && strcmp(value, "off"))) goto invalid;
        native_index = xbp_display.native_wide = !strcmp(value, "on");
        addon = "xbox_widescreen";
    } else if (!strcmp(key, "--aspect")) {
        f32 ratio;
        if (!value || !gfx_aspect_parse(!strcmp(value, "auto") ? "fit" : value, &ratio) ||
            !isfinite(ratio)) goto invalid;
        g_gfx.aspect_set = 1;
        g_gfx.aspect = ratio;
        addon = "xbox_widescreen";
    } else return 0;
#ifdef XBP_GPU_REPLAY
    if (!strcmp(addon, "xbox_render")) xbp_display.render = 1;
    else xbp_display.horplus = 1;
    return 2;
#else
    /* A saved or explicit per-module switch still wins over its tuning
     * options. A scripted silent play run needs an explicit enable. */
    int argc;
    char *const *args = host_args(&argc);
    size_t len = strlen(addon);
    for (int i = 1; i + 1 < argc; i++) {
        if (!strncmp(args[i], "--addon.", 8) && !strcmp(args[i] + 8, addon)) return 2;
        if (!strcmp(args[i], "--addon") && !strncmp(args[i+1], addon, len) &&
            (args[i+1][len] == '=' || !args[i+1][len])) return 2;
    }
    return port_addons_option("--addon", addon);
#endif
invalid:
    fprintf(stderr, "Invalid %s %s\n", key, value ? value : "");
    return -1;
}

#ifndef XBP_GPU_REPLAY
#include "xbp_wide_cull.h"
static int start_render(void) { return xbp_display.render = 1; }
static int start_wide(void)
{
    if (xbp_display.native_wide && !g_gfx.aspect_set) gfx_set_aspect("16:9");
    if (g_gfx.wide_k < 4.0f / 3.0f - 0.0001f) xbp_display.native_wide = 0;
    wide_cull_start();
    return xbp_display.horplus = 1;
}
static void stop_render(void) { xbp_display.render = 0; }
static void stop_wide(void)
{
    wide_cull_stop();
    xbp_display.horplus = 0;
}
static int get_native(void) { return native_index; }
static void set_native(int n) { native_index = n; }
static int get_res(void) { return res_index; }
static int get_ms(void) { return ms_index; }
static void set_res(int n) { res_index = n; }
static void set_ms(int n) { ms_index = n; }
static int get_shape(void)
{
    for (unsigned i = 1; i < LENGTH(aspects); i++) {
        f32 ratio;
        if (gfx_aspect_parse(aspects[i], &ratio) && fabsf(gfx_aspect() - ratio) < 0.0001f) return (int)i;
    }
    return gfx_aspect() ? -1 : 0;
}
static void set_shape(int n) { gfx_set_aspect(n ? aspects[n] : "fit"); }

static const PortAddon render = {
    "xbox_render", "Enhanced rendering", "Internal resolution and MSAA", "Display",
    1, 0, NULL, start_render, stop_render, NULL, NULL
};
static const PortAddon wide = {
    "xbox_widescreen", "Hor+ widescreen", "Expand the scene and preserve 4:3 UI", "Display",
    1, 0, NULL, start_wide, stop_wide, NULL, NULL
};
static const PortMenuItem settings[] = {
    {"Display", "Internal resolution (next start)", PORT_MENU_CHOICE, "internal-res", get_res, set_res,
     resolutions, resolutions, LENGTH(resolutions), NULL, 0},
    {"Display", "MSAA (next start)", PORT_MENU_CHOICE, "msaa", get_ms, set_ms,
     samples, samples, LENGTH(samples), NULL, 0},
    {"Display", "Xbox aspect", PORT_MENU_CHOICE, "aspect", get_shape, set_shape,
     aspect_labels, aspects, LENGTH(aspects), NULL, 0},
    {"Display", "Native Xbox 16:9 (next start)", PORT_MENU_CHECK, "xbox-native-wide",
     get_native, set_native, NULL, NULL, 0, NULL, 0}
};
const PortMenuItem *console_menu_extra(unsigned *count)
{
    static PortMenuItem combined[LENGTH(settings) + PORT_ADDONS_MAX];
    *count = LENGTH(settings);
    if (xbp_local.menu && xbp_local.count <= PORT_ADDONS_MAX) {
        memcpy(combined, settings, sizeof settings);
        memcpy(combined + *count, xbp_local.menu, xbp_local.count * sizeof *combined);
        *count += xbp_local.count;
        return combined;
    }
    return settings;
}

void xbp_display_register(void)
{
    xbp_display.scale = xbp_display.samples = 1;
    port_addon_register(&render);
    port_addon_register(&wide);
    xbp_bundled_register();
}
#endif
