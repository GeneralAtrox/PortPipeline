/* The Dreamcast kit's side of the port base (base/console.h): the identity, the picture, and the few hooks the base
 * calls into the machine through. Everything else the Dreamcast does is in the rest of runtime/, pvr/ and sdk/. */
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "region_guard.h"
#include "port.h"
#include "platform.h"
#include "gfx/gfx.h"
#include "lockstep.h"
#include "lockstep_parts.h"
#include "scene_dump.h"
#include "scene_json.h"
#include "host.h"
#include "game_log.h"
#include "path_utf8.h"
#include "dc_native_c.h"

#ifndef PORT_DC_HARDWARE_HLE
#define PORT_DC_HARDWARE_HLE 0
#endif
#ifndef PORT_DC_HOOKS
#define PORT_DC_HOOKS 0
#endif
#ifndef PORT_DC_PATCHES
#define PORT_DC_PATCHES 0
#endif
#ifndef PORT_DC_OBSERVERS
#define PORT_DC_OBSERVERS 0
#endif

static const unsigned *dc_sim_rates(void)
{
    static const unsigned stock[] = {PORT_VBLANK_HZ, 0};
#ifdef PORT_DC_NATIVE_C
    if (port_native_c.choices[0]) return port_native_c.choices;
#endif
    return stock;
}

/* host_main handles --version before kit startup. Keep the generated entry
 * and the installer's one-line port_version unchanged. */
static char dc_version[1536];
static void version_add(const char *fmt, ...)
{
    size_t used = strlen(dc_version);
    va_list args;
    va_start(args, fmt);
    vsnprintf(dc_version + used, sizeof dc_version - used, fmt, args);
    va_end(args);
}

static void version_counts(void)
{
    unsigned functions = 0;
    unsigned char digest[32] = {0}; /* zeros without native C, as netplay takes it (base/np_identity.c) */
    const unsigned *hz = dc_sim_rates();
#ifdef PORT_DC_NATIVE_C
    functions = port_native_c.n;
    memcpy(digest, port_native_c.digest, sizeof digest);
#endif
    version_add("\nhook_count: %u\npatch_count: %u\nhardware_hle_count: %u", (unsigned)PORT_DC_HOOKS,
                (unsigned)PORT_DC_PATCHES, (unsigned)PORT_DC_HARDWARE_HLE);
    version_add("\nnative_c_count: %u\nnative_c_digest: ", functions);
    for (unsigned i = 0; i < sizeof digest; i++) version_add("%02x", digest[i]);
    version_add("\nobserver_count: %u\nsim_hz: %u", (unsigned)PORT_DC_OBSERVERS, *hz);
    while (*++hz) version_add(",%u", *hz);
}

static void __cdecl dc_version_init(void)
{
    /* Save-state IDs and scene files must keep the original version. */
    strcpy_s(dc_version, sizeof dc_version, port_version);
    for (int i = 1; i < __argc; ++i) {
        if (strcmp(__argv[i], "--version")) continue;
        version_counts();
        break;
    }
}
#pragma section(".CRT$XCU", read)
__declspec(allocate(".CRT$XCU")) void (__cdecl *const dc_version_ctor)(void) = dc_version_init;
#pragma comment(linker, "/include:_dc_version_ctor")

const PortConsole port_console = {
    "dreamcast", "Dreamcast", PORT_GAME_NAME, dc_version, 640u, 480u, PORT_VBLANK_HZ,
    PORT_CONSOLE_SPEED | PORT_CONSOLE_FPSCAP | PORT_CONSOLE_STATE_REPLAY | PORT_CONSOLE_FCAP,
    0, NULL,
#ifdef PORT_DC_NATIVE_C
    port_native_c.digest,
#else
    NULL,
#endif
    dc_sim_rates
};

/* ---- the scene dump ---- */
const u8 *console_guest_ptr(u32 addr, u32 size)
{
    u32 a = guest_fold(addr);
    if (!guest_is_ram(a) || !guest_is_ram(guest_fold(addr + size - 1u))) return NULL;
    return (const u8 *)(uintptr_t)a;
}

void console_replay_args(struct Json *j, int after)
{
    if (!after) {
        scene_carry(j, "--disc", 1);
    } else {
        scene_carry(j, "--vmu", 0);
        scene_carry(j, "--thunks", 0);
        scene_carry(j, "--check-fsca", 1);
    }
}

int console_capture_bmp(const char *path) { return gfx_capture_bmp(path); }
int console_capture_rgb(u8 *rgb, u32 w, u32 h) { return gfx_capture_rgb(rgb, w, h); }

void console_view(PortView *v)
{
    v->out_w = g_gfx.out_w;
    v->out_h = g_gfx.out_h;
    v->frame_w = g_gfx.frame_w;
    v->frame_h = g_gfx.frame_h;
    v->headless = g_gfx.headless;
    v->warp = g_gfx.warp;
    v->presented_fps = (float)gfx_presented_fps();
}

/* --watch ADDR@FROM:TO: the emulator-side write watch on a game word (lockstep.c); a guest address in P1 form. */
void console_watch(u32 word, u32 tick) { lockstep_watch(word ? (volatile u32 *)(uintptr_t)(word | 0x80000000u) : NULL, tick); }

int console_poke(u32 addr, u8 value)
{
    u32 a = guest_fold(addr);
    if (!guest_is_ram(a)) return 0;
    *(u8 *)(uintptr_t)a = value;
    return 1;
}

/* ---- the answer-key emulator ---- */
int console_lockstep_pad(HostPad *pad) { return lockstep_pad(pad); }
s32 console_lockstep_timer(s32 live) { return lockstep_timer(live); }
int console_lockstep_time(HostTime *t) { return lockstep_time(t); }

/* ---- the menu bar: Display > VMU screen, Display > Texture pack ---- */
static const char *const k_vmu_labels[] = {"&Off", "&Beside the picture", "O&ver the picture (top left)"};
static const char *const k_vmu_values[] = {"off", "side", "over"}; /* gfx_vmu_mode_name's words */
static PortMenuItem k_menu[] = {
    {"Display", "V&MU screen", PORT_MENU_CHOICE, "vmu-screen", gfx_vmu_mode, gfx_vmu_set_mode, k_vmu_labels, k_vmu_values, 3,
     NULL},
    {"Display", "&Texture pack", PORT_MENU_CHOICE, "texture-pack", pvr_pack_choice, pvr_pack_set_choice, NULL, NULL, 0,
     pvr_pack_available},
};

/* Game > the game's own on/off settings (game.json menu_checks): each is the settings file's game.NAME, which the game reads
 * with port_setting_get_int (on is 1), so a choice applies from the game's next read of it; off unless chosen, or on when
 * the entry's "default" is true (never in a check run). A texture pack line's if= word reads one through
 * port_menu_check_on, and a choice reloads the pack at once. An entry whose file is not in the data folder is greyed, and
 * the log says why. */
#ifdef PORT_MENU_CHECKS
typedef struct MenuCheck {
    const char *label, *setting, *needs;
    int on; /* its default: game.json "default" */
} MenuCheck;
static const MenuCheck k_checks[] = {PORT_MENU_CHECKS};
enum { N_CHECKS = (int)(sizeof k_checks / sizeof k_checks[0]) };
static int g_check_next[4] = {-1, -1, -1, -1}; /* chosen in this run */
static int g_check_told[4];
static int check_get(int i)
{
    int def = k_checks[i].on && !host_fixed_clock();
    return g_check_next[i] >= 0 ? g_check_next[i] : port_setting_get_int(k_checks[i].setting, def) != 0;
}
static void check_set(int i, int on)
{
    g_check_next[i] = on != 0;
    pvr_pack_refresh();
}
static int check_available(int i)
{
    char path[1024];
    DWORD at;
    if (!k_checks[i].needs[0]) return 1;
    snprintf(path, sizeof path, "%s/%s", host_data_folder(), k_checks[i].needs);
    at = port_file_attributes(path);
    if (at != INVALID_FILE_ATTRIBUTES && !(at & FILE_ATTRIBUTE_DIRECTORY)) return 1;
    if (!g_check_told[i]) port_log("menu: %s is greyed: %s is not there\n", k_checks[i].label, path);
    if (!g_check_told[i]) game_log_line("menu: %s is greyed: %s is not there", k_checks[i].label, path);
    g_check_told[i] = 1;
    return 0;
}
#define CHECK_FNS(n)                                                                                                   \
    static int check_get##n(void) { return check_get(n); }                                                            \
    static void check_set##n(int on) { check_set(n, on); }                                                            \
    static int check_available##n(void) { return check_available(n); }
CHECK_FNS(0)
CHECK_FNS(1)
CHECK_FNS(2)
CHECK_FNS(3)
static int (*const k_check_get[4])(void) = {check_get0, check_get1, check_get2, check_get3};
static void (*const k_check_set[4])(int) = {check_set0, check_set1, check_set2, check_set3};
static int (*const k_check_available[4])(void) = {check_available0, check_available1, check_available2, check_available3};
#endif

int port_menu_check_on(const char *setting)
{
#ifdef PORT_MENU_CHECKS
    for (int i = 0; i < N_CHECKS && i < 4; i++)
        if (!strcmp(k_checks[i].setting, setting)) return check_get(i);
#endif
    return host_fixed_clock() ? 0 : port_setting_get_int(setting, 0) != 0;
}

const PortMenuItem *console_menu_extra(unsigned *count)
{
    static PortMenuItem menu[sizeof k_menu / sizeof k_menu[0] + 4];
    unsigned n = 0;
    k_menu[1].n_choices = pvr_pack_choices(&k_menu[1].choices, &k_menu[1].values); /* what this release carries */
    for (unsigned i = 0; i < sizeof k_menu / sizeof k_menu[0]; i++) menu[n++] = k_menu[i];
#ifdef PORT_MENU_CHECKS
    for (int i = 0; i < N_CHECKS && i < 4; i++) {
        PortMenuItem e = {"Game", k_checks[i].label, PORT_MENU_CHECK, k_checks[i].setting, k_check_get[i], k_check_set[i],
                          NULL, NULL, 0, k_check_available[i]};
        menu[n++] = e;
    }
#endif
    *count = n;
    return menu;
}

/* ---- input ---- */
void console_pads_changed(void) { pad_style_poll(); }

/* ---- the launcher contract: is this disc the game (base/install.c does the rest) ---- */
int console_install(const char *image, const char *work, const char *assets) /* the disc copy (install.c) */
{
    (void)image;
    (void)work;
    (void)assets;
    return -1;
}

/* Setup and play hash exactly the bytes play will load, before any loose files or thunks. */
int dc_verify_boot(PortDisc *d, char boot[32], u8 **data, u32 *size)
{
    static const char *const accepted[] = PORT_BOOT_SHA256;
    u8 ip[2048];
    char detected[128], sha[65];
    *data = NULL;
    if (!disc_read_ip(d, ip)) return port_media_fail(4, "Cannot read the Dreamcast data track.");
    if (!port_desc_dc_ip(ip, sizeof ip, detected, sizeof detected))
        return port_media_mismatch(detected, "a Dreamcast GD-ROM");
    if (PORT_BOOT_FILE[0]) strncpy_s(boot, 32, PORT_BOOT_FILE, _TRUNCATE);
    else {
        int n = 0;
        while (n < 16 && ip[0x60+n] > ' ') ++n;
        memcpy(boot, ip + 0x60, n);
        boot[n] = 0;
    }
    if (!boot[0]) return port_media_fail(5, "%s has no boot file name.", detected);
    *data = disc_read_file(d, boot, size);
    if (!*data && disc_read_error(d)) return port_media_fail(4, "Cannot read %s from %s.", boot, detected);
    if (!*data) return port_media_fail(5, "%s has no boot file %s.", detected, boot);
    if (!port_sha256_hex(*data, *size, sha)) return port_media_fail(1, "Cannot hash %s.", boot);
    port_log("media: %s, %s SHA-256 %s\n", detected, boot, sha);
    if (!accepted[0][0]) return 0; /* legacy development builds without a digest */
#ifdef PORT_REGION_PRODUCTS
    /* Rows sharing one boot file (Hydro Thunder's Europe and USA) are told apart by IP.BIN's product number. */
    static const char *const products[] = PORT_REGION_PRODUCTS;
    /* Runs of spaces count as one ("T1401D  50"), as region_config.py and Phangrade's own header reader keep them. */
    char product[11];
    unsigned len = 0;
    for (unsigned k = 0; k < 10 && ip[0x40+k]; ++k)
        if (ip[0x40+k] != ' ' || (len && product[len-1] != ' ')) product[len++] = (char)ip[0x40+k];
    while (len && product[len-1] == ' ') --len;
    product[len] = 0;
#endif
    for (unsigned i = 0; accepted[i][0]; ++i) {
        if (strcmp(accepted[i], sha)) continue;
#ifdef PORT_REGION_PRODUCTS
        if (products[i][0] && strcmp(products[i], product)) continue;
#endif
        port_region_select(i);
#ifdef PORT_REGION_NAMES
        static const char *const names[] = PORT_REGION_NAMES;
        port_log("media: region %s\n", names[i]);
#endif
        return 0;
    }
#ifdef PORT_REGION_LABELS
    return port_media_mismatch(detected, PORT_REGION_LABELS);
#else
    char supported[160];
    snprintf(supported, sizeof supported, "%s with boot SHA-256 starting %.16s%s", PORT_GAME_ID, accepted[0],
             accepted[1][0] ? " or another listed boot" : "");
    return port_media_mismatch(detected, supported);
#endif
}

int console_check_image(const char *image)
{
    char boot[32];
    u8 *data;
    u32 size;
    PortDisc *d = disc_open(image);
    if (!d) return port_media_fail(4, "Cannot open Dreamcast image %s.", image);
    int code = dc_verify_boot(d, boot, &data, &size);
    free(data);
    disc_close(d);
    return code;
}

/* ---- the pad: the controller's buttons, each taking any host button (Input > Controls, base/input_bind.c). The game reads
 * the HostPad, an assignment has pressed the default button in it by then. ---- */
static const PortAction k_actions[] = {
    {"A", "A"},   {"B", "B"},     {"X", "X"},       {"Y", "Y"},       {"START", "START"}, {"UP", "UP"},
    {"DOWN", "DOWN"}, {"LEFT", "LEFT"}, {"RIGHT", "RIGHT"}, {"LT", "LT"}, {"RT", "RT"},
};

const PortAction *console_actions(unsigned *count)
{
    *count = (unsigned)(sizeof k_actions / sizeof k_actions[0]);
    return k_actions;
}

static unsigned fps_cap;
void extra_set_fps(unsigned fps) { fps_cap = fps; }
unsigned extra_fps(void) { return fps_cap; }
