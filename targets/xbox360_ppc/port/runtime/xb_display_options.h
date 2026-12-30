/* Included by xb_main.c. The base delivers settings before the command line,
 * and excludes saved choices from headless and fixed-clock checks. */
#include "port_addon.h"
#include "xb_display.h"

XbDisplay xb_display;
static XbDisplay requested;
static int size_index, aspect_index, requested_size, requested_aspect, forced_off;
static float aspect_ratio;
static const char *const sizes[] = {"auto", "1x", "2x", "3x", "4x", "1920x1080", "2560x1440", "3840x2160"};
static const char *const shapes[] = {"auto", "16:9", "16:10", "21:9", "32:9", "4:3"};
#define XB_COUNT(a) (sizeof(a) / sizeof((a)[0]))

static int size_get(void) { return size_index; }
static void size_set(int i) { size_index = i; }
static int shape_get(void) { return aspect_index; }
static void shape_set(int i) { aspect_index = i; }
static int display_available(void) { return !forced_off && !session_replaying(); }

const PortMenuItem *xb_display_menu(unsigned *count)
{
    static const PortMenuItem items[] = {
        {"Display", "&Internal resolution (next start)", PORT_MENU_CHOICE, "internal-res", size_get, size_set,
         sizes, sizes, XB_COUNT(sizes), display_available, 0},
        {"Display", "Scene &aspect (next start)", PORT_MENU_CHOICE, "aspect", shape_get, shape_set,
         shapes, shapes, XB_COUNT(shapes), display_available, 0}
    };
    *count = XB_COUNT(items);
    return items;
}

static int preset(const char *value, const char *const *choices, unsigned n)
{
    for (unsigned i = 0; i < n; i++) if (!strcmp(value, choices[i])) return (int)i;
    return 0;
}

static int parse_size(const char *v)
{
    XbDisplay d = {0};
    if (!v || !*v) return 0;
    if (v[0] >= '1' && v[0] <= '4' && v[1] == 'x' && !v[2]) d.multiple = (unsigned)(v[0] - '0');
    else if (strcmp(v, "auto")) {
        char *end;
        if (v[0] < '0' || v[0] > '9') return 0;
        d.width = strtoul(v, &end, 10);
        if ((*end != 'x' && *end != 'X') || end[1] < '0' || end[1] > '9') return 0;
        d.height = strtoul(end + 1, &end, 10);
        if (*end || !d.width || !d.height || d.width > 8192 || d.height > 8192) return 0;
    }
    requested = d;
    size_index = preset(v, sizes, XB_COUNT(sizes));
    return 1;
}

static int resolution_start(void)
{
    xb_display.width = requested.width;
    xb_display.height = requested.height;
    xb_display.multiple = requested.multiple;
    return 1;
}

static int aspect_start(void)
{
    xb_display.aspect = 1;
    if (requested_aspect) {
        g_gfx.aspect_set = 1;
        g_gfx.aspect = aspect_ratio;
    }
    return 1;
}

int xb_display_register(void)
{
    static const PortAddon resolution = {
        "x360_resolution", "Internal resolution override", "Set host render target size with --internal-res auto|1x..4x|WxH",
        "Display", 1, 0, NULL, resolution_start, NULL, NULL, NULL
    };
    static const PortAddon aspect = {
        "x360_aspect", "Widen 3D view", "Fit the scene to --aspect auto|W:H and preserve HUD proportions",
        "Display", 1, 0, NULL, aspect_start, NULL, NULL, NULL
    };
    return port_addon_register(&resolution) && port_addon_register(&aspect);
}

int xb_display_option(const char *a, const char *v)
{
    if (!strcmp(a, "--present")) return v ? 2 : -1;
    if (!strcmp(a, "--fps") && v) {
        extra_set_fps((unsigned)atoi(v));
        return 2;
    }
    if (!strcmp(a, "--internal-res")) {
        if (!parse_size(v)) return -1;
        requested_size = 1;
        return 2;
    }
    if (!strcmp(a, "--aspect")) {
        if (!v || !gfx_aspect_parse(!strcmp(v, "auto") ? "fit" : v, &aspect_ratio) || !isfinite(aspect_ratio)) return -1;
        aspect_index = preset(v, shapes, XB_COUNT(shapes));
        requested_aspect = 1;
        return 2;
    }
    if (!strcmp(a, "--addons") && v && !strcmp(v, "off")) forced_off = 1;
    return port_addons_option(a, v);
}

/* A check with an explicit display switch is a feature test. Respect explicit
 * per-add-on choices regardless of their position relative to the switch. */
static void display_init(int argc, char **argv)
{
    int check = g_gfx.headless || host_fixed_clock() || input_scripted();
    if (check) {
        if (requested_size) port_addons_option("--addon", "x360_resolution");
        if (requested_aspect) port_addons_option("--addon", "x360_aspect");
        for (int i = 1; i + 1 < argc; i++)
            if (!strcmp(argv[i], "--addon")) port_addons_option("--addon", argv[++i]);
    }
    port_addons_init(!check);
    port_log("addons: active %08x\n", port_addons_active_mask());
}
