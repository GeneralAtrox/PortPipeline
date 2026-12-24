/* The Saturn kit's side of the port base (base/console.h): the identity, the picture, guest memory for the scene dump and
 * the few hooks the base calls into the machine through. The rest of the Saturn is the other sat_*.c files.
 *
 * Nearest existing: runtime/console_dc.c (the Dreamcast's side of the same interface). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "sat.h"
#include "sat_sys.h"
#include "sat_vdp.h"
#include "sat_disc.h"
#include "sat_scsp.h"
#include "sat_cd.h"
#include "sat_part.h"
const PortMenuItem *sat_level_menu(void); /* sat_level.c */
const PortMenuItem *sat_logos_menu(void); /* sat_logos.c */
#include "sat_game.h"
#include "sat_net.h"
#include "console.h"
#include "region_guard.h"
#include "scene_json.h"
#include "scene_dump.h"
#include "present_cpu.h"
#include "sat_gpu.h"
#include "sat_display.h"
#include "lockstep_vb.h"

#define SAT_CONSOLE_FLAGS (PORT_CONSOLE_FPSCAP | PORT_CONSOLE_ONLINE | PORT_CONSOLE_SPEED | PORT_CONSOLE_FCAP | PORT_CONSOLE_STEP_LITE) /* online play (sat_net.c): the Online menu */
const PortConsole port_console = {"saturn", "Saturn", SAT_GAME_NAME, "saturn kit 1", 320u, 224u, SAT_FRAME_HZ, SAT_CONSOLE_FLAGS};

/* ---- run state ---- */
u32 port_vblank_count(void) { return sat_vblank_count(); }

int port_extra_drawing(void) { return sat_inb_drawing(); } /* in-between frames: sat_inb.c */

/* ---- the scene dump: the SH-2's memory is big-endian, so a scalar is handed over byte-reversed (the dump reads host
 * order). A field of 2, 4 or 8 bytes is a number; a longer one is a string or a block and is read as it lies. ---- */
const u8 *console_guest_ptr(u32 addr, u32 size)
{
    static u8 scratch[8][16]; /* the dump holds a few pointers at once */
    static unsigned next;
    const u8 *p = NULL;
    u32 a = addr & 0x1fffffffu; /* the cached (0x06) and uncached (0x26) mirrors are the same memory */
    if (!size) return NULL;
    if (a >= SAT_WRAM_H_BASE && a - SAT_WRAM_H_BASE <= SAT_WRAM_SIZE - size) p = sat_ram_h() + (a - SAT_WRAM_H_BASE);
    else if (a >= SAT_WRAM_L_BASE && a - SAT_WRAM_L_BASE <= SAT_WRAM_SIZE - size) p = sat_ram_l() + (a - SAT_WRAM_L_BASE);
    if (!p || (size != 2 && size != 4 && size != 8)) return p;
    u8 *out = scratch[next++ & 7];
    for (u32 i = 0; i < size; i++) out[i] = p[size - 1 - i];
    return out;
}

/* The video chips' state: what a Saturn game does to the picture shows in these before anything on the CPU's side. */
void console_scene_extra(struct Json *j)
{
    u16 r2[8];
    json_f(j, ",\n    \"vdp1\": {\"tvmr\": %u, \"fbcr\": %u, \"ptmr\": %u, \"ewdr\": %u}", (sat_v1_reg[0] << 8) | sat_v1_reg[1],
           (sat_v1_reg[2] << 8) | sat_v1_reg[3], (sat_v1_reg[4] << 8) | sat_v1_reg[5], (sat_v1_reg[6] << 8) | sat_v1_reg[7]);
    for (int i = 0; i < 8; i++) r2[i] = (u16)((sat_v2_reg[i * 2] << 8) | sat_v2_reg[i * 2 + 1]);
    json_f(j, ",\n    \"vdp2\": {\"tvmd\": %u, \"exten\": %u, \"tvstat\": %u, \"vram_size\": %u, \"ramctl\": %u, \"cyc_a0\": %u}", r2[0], r2[1],
           r2[2], r2[3], (sat_v2_reg[0x0e] << 8) | sat_v2_reg[0x0f], (sat_v2_reg[0x10] << 8) | sat_v2_reg[0x11]);
    json_f(j, ",\n    \"frame\": {\"width\": %u, \"height\": %u, \"vblank\": %u}", sat_frame_w, sat_frame_h, sat_vblank_count());
}

/* A frame's live numbers (base/console.h): the VDP1's list, the SCSP's slots and the disc music. */
static void telemetry(ConsoleTelemetry *t, struct Json *x)
{
    u32 gaps, lost, dry;
    sat_cdda_stats(&gaps, &lost, &dry);
    t->underruns = gaps;
    json_f(x, ",\"vdp1\":{\"commands\":%u,\"gpu_commands\":%u},\"scsp\":{\"voices\":%u},\"cdda\":{\"gaps\":%u,\"lost\":%u,\"dry\":%u}",
           sat_v1_commands(), sat_v1g_cmds, sat_mix_active(), gaps, lost, dry);
}
void sat_telemetry_begin(void) { console_telemetry = telemetry; }

void console_replay_args(struct Json *j, int after)
{
    if (!after) {
        scene_carry(j, "--disc", 1);
        scene_carry(j, "--image", 1);
    } else {
        scene_carry(j, "--cdrate", 0);
#ifdef SAT_GROUND_SHADOW_PMOD
        json_f(j, " --ground-shadows %s", sat_v1_ground_shadows > 0 ? "under" : "original"); /* the play run's, from its settings too */
#endif
    }
}

/* The frame as composed, to a 24-bit BMP. */
int console_capture_bmp(const char *path)
{
    const u32 w = sat_frame_w, h = sat_frame_h, row = (w * 3u + 3u) & ~3u;
    u8 head[54] = {'B', 'M'};
    FILE *f;
    u8 *line;
    if (!w || !h) return 0;
    sat_frame_now();
    if (fopen_s(&f, path, "wb")) return 0;
    line = (u8 *)calloc(1, row);
    if (!line) {
        fclose(f);
        return 0;
    }
    *(u32 *)(head + 2) = 54u + row * h;
    *(u32 *)(head + 10) = 54u;
    *(u32 *)(head + 14) = 40u;
    *(s32 *)(head + 18) = (s32)w;
    *(s32 *)(head + 22) = (s32)h;
    *(u16 *)(head + 26) = 1;
    *(u16 *)(head + 28) = 24;
    fwrite(head, 1, sizeof head, f);
    for (u32 y = h; y-- > 0;) {
        for (u32 x = 0; x < w; x++) {
            u32 c = sat_frame[y * w + x];
            line[x * 3] = (u8)c;
            line[x * 3 + 1] = (u8)(c >> 8);
            line[x * 3 + 2] = (u8)(c >> 16);
        }
        fwrite(line, 1, row, f);
    }
    free(line);
    fclose(f);
    return 1;
}

/* The composed frame sampled to w x h RGB8 (--step-ipc shot_rgb): read from RAM, no file. */
int console_capture_rgb(u8 *rgb, u32 w, u32 h)
{
    const u32 fw = sat_frame_w, fh = sat_frame_h;
    if (!fw || !fh) return 0;
    sat_frame_now();
    for (u32 y = 0; y < h; y++)
        for (u32 x = 0; x < w; x++, rgb += 3) {
            u32 c = sat_frame[(y * fh / h) * fw + x * fw / w];
            rgb[0] = (u8)(c >> 16), rgb[1] = (u8)(c >> 8), rgb[2] = (u8)c;
        }
    return 1;
}

void console_view(PortView *v)
{
    memset(v, 0, sizeof *v);
    v->headless = sat_video_headless();
    if (v->headless) {
        v->out_w = v->frame_w = sat_frame_w;
        v->out_h = v->frame_h = sat_frame_h;
    } else {
        cpu_present_view(v);
    }
}

void console_watch(u32 word, u32 tick)
{
    (void)word;
    (void)tick;
}

int console_poke(u32 addr, u8 value)
{
    /* Only work RAM and its uncached alias. Never route a test poke to an I/O register. */
    u32 a = addr & ~0x20000000u;
    if (a - SAT_WRAM_L_BASE >= SAT_WRAM_SIZE && a - SAT_WRAM_H_BASE >= SAT_WRAM_SIZE) return 0;
    wr8(a, value);
    return 1;
}

/* ---- the answer-key emulator (base/lockstep_vb.c; tools/lockstep_bizhawk.py plays BizHawk, Mednafen's Saturn core):
 * the watch list reads work RAM high (either mirror, 0x06/0x07 and their cache-through 0x26/0x27) and low as the SH-2
 * does, big-endian; the pads and the SMPC's clock come from the paired emulator frame. No timer: the game counts its
 * own frames. ---- */
static u8 *ls_at(u32 a)
{
    u32 p = a & 0x1fffffffu;
    if (a & 3u) return NULL;
    if (p >> 24 == 6u || p >> 24 == 7u) return sat_ram_h() + (p & (SAT_WRAM_SIZE - 1u));
    if (p - SAT_WRAM_L_BASE < SAT_WRAM_SIZE) return sat_ram_l() + (p - SAT_WRAM_L_BASE);
    return NULL;
}
static int ls_word(u32 a, u32 *w)
{
    const u8 *p = ls_at(a);
    if (!p) return 0;
    *w = (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
    return 1;
}
static volatile u32 *ls_host(u32 a) { return (volatile u32 *)ls_at(a); }
static const LsMem k_ls_mem = {ls_word, ls_host, NULL, NULL};
void sat_lockstep_init(void) { lsv_init(&k_ls_mem); }

int console_lockstep_pad(HostPad *pad) { return lsv_pad(pad); }

s32 console_lockstep_timer(s32 live) { return live; }

int console_lockstep_time(HostTime *t) { return lsv_time(t); }

/* ---- the menu bar: Display > Fast disc loads (sat_cd.c), Native movie player (sat_movie.c) for a game that names its
 * movie routine, Shadows for a game that names its floor shadows
 * (sat_vdp1_list.c) and Game > Skip the opening logos (sat_logos.c); Game > Edited arena for a game with an editable level
 * (sat_level.c); a team fight is chosen in the game's own FIGHT menu (sat_menus.c) and a model part's versions as new head
 * types in its own part choice (sat_heads.c). A load's speed is kept in the recording at start, so a change applies from the
 * next start. While an online match is on, those that change the game (fast loads, the movie player) are greyed: the joiner
 * plays the host's (sat_net_setup.c). ---- */
static int g_fast_next = -1;
static int alone(void) { return !sat_net_on(); }
static int fast_get(void) { return g_fast_next >= 0 ? g_fast_next : sat_cd_fast_loads > 0; }
static void fast_set(int on) { g_fast_next = on != 0; }
static const char *const k_shadow_labels[] = {"&Under what stands on them", "In the game's &order (as on the Saturn)"};
static const char *const k_shadow_values[] = {"under", "original"};
static int shadows_get(void) { return sat_v1_ground_shadows > 0 ? 0 : 1; }
static void shadows_set(int choice) { sat_v1_ground_shadows = choice == 0; }
static int inb_get(void) { return sat_inb_on > 0; }
static void inb_set(int on) { sat_inb_on = on != 0; } /* applied at the next vertical blank (sat_inb.c) */

static const char *const k_v1s_labels[] = {"&Original (as on the Saturn)", "&2x", "&4x", "&Screen (the window's)"};
static const char *const k_v1s_values[] = {"1", "2", "4", "screen"};

static const PortMenuItem k_menu[] = {
    {"Display", "Fast &disc loads (from the next start)", PORT_MENU_CHECK, "cd-fast-loads", fast_get, fast_set, NULL, NULL, 0, alone},
    {"Display", "&In-between frames", PORT_MENU_CHECK, "in-between", inb_get, inb_set, NULL, NULL, 0, NULL},
    {"Display", "&Shadows", PORT_MENU_CHOICE, "ground-shadows", shadows_get, shadows_set, k_shadow_labels, k_shadow_values, 2, NULL},
    {"Display", "Native mo&vie player (from the next start)", PORT_MENU_CHECK, "movie-native", sat_movie_get, sat_movie_set, NULL, NULL, 0, alone},
    {"Display", "VDP1 &resolution", PORT_MENU_CHOICE, "vdp1-scale", sat_v1g_scale_get, sat_v1g_scale_set, k_v1s_labels, k_v1s_values, 4, sat_v1g_on},
};

/* The plug-in backup memory cartridge (sat_bup.c device 1): a kit-wide option because it is console hardware, not one game's
 * improvement (Dragon Force's Record needs it; any game may look for one). On in play runs, off in checks, scripted runs and
 * replays, which then see the console exactly as before; a recording made with it on keeps the note "*memory-cartridge". */
static const PortOption k_options[] = {
    {"memory-cartridge", "Game", "Backup memory &cartridge (from the next start)", PORT_MENU_CHECK, NULL, NULL, 0u, 1u, 0u,
     PORT_OPTION_NOTE, NULL},
};
const PortOptions port_console_options = {k_options, 1u};

const PortMenuItem *console_menu_extra(unsigned *count)
{
    static PortMenuItem menu[12];
    unsigned n = 0;
    sat_display_menu(menu, &n);
    if (SAT_G(addon_defaults)) { /* the registry owns the legacy switches */
        if (sat_v1g_wanted()) menu[n++] = k_menu[4];
        *count = n;
        return menu;
    }
    menu[n++] = k_menu[0];
    menu[n++] = k_menu[1];
    if (sat_v1g_wanted()) menu[n++] = k_menu[4]; /* --vdp1 gpu (sat_v1g.c) */
#ifdef SAT_GROUND_SHADOW_PMOD
    menu[n++] = k_menu[2];
#endif
#ifdef SAT_MOVIE_FN
    menu[n++] = k_menu[3];
#endif
    if (sat_logos_menu()) menu[n++] = *sat_logos_menu(); /* Game > Skip the opening logos (sat_logos.c) */
    if (sat_level_menu()) menu[n++] = *sat_level_menu(); /* Game > Edited arena, greyed online (sat_level.c) */
    if (sat_game_menu()) menu[n++] = *sat_game_menu(); /* the game's own entry (sat_hooks.h; Dragon Force: Quick dialogue) */
    *count = n;
    return menu;
}

void console_pads_changed(void) {}

/* ---- the presenter's hooks: a CPU frame goes through base/present_cpu.c, which has no overlay; a game with game.json
 * "widescreen", or whose own code has a wide hook, has its picture composed wider in a play run (sat_wide.c) ---- */
int console_present_option(const char *arg, const char *value)
{
    (void)arg;
    (void)value;
    return 0;
}
void console_present_over(void *back_buffer) { (void)back_buffer; }
void console_present_release(void) {}
#ifdef SAT_WIDESCREEN
int console_widens(void) { return sat_display.enabled; }
#else
int console_widens(void) { return sat_display.enabled && sat_game_wide_set(); } /* the game's own code picks its wide pictures (sat_hooks.h wide) */
#endif
int extra_interp(void) { return sat_inb_live(); }
void extra_set_fps(unsigned fps) { cpu_present_set_fps(fps); } /* the menu's cap: the showing thread's rate */
unsigned extra_fps(void) { return cpu_present_fps(); }

/* ---- the launcher contract: is this disc the game (base/install.c does the rest) ---- */
int console_install(const char *image, const char *work, const char *assets) /* the disc copy (install.c) */
{
    (void)image;
    (void)work;
    (void)assets;
    return -1;
}

/* A disc's identity matters even if a development run overrides the code file. */
static int verified_disc(const char *cue, u8 **buf, u32 *n)
{
    u8 raw[SAT_SECTOR];
    const u8 *hdr = raw + 16;
    char detected[128], why[400];
    if (sat_disc_open(cue) || !sat_disc_read(150, raw))
        return port_media_fail(4, "Cannot read the Saturn disc %s.", cue);
    if (!port_desc_sat_ip(hdr, sizeof raw - 16, detected, sizeof detected))
        return port_media_mismatch(detected, "a Saturn disc");
#ifdef SAT_PRODUCT
    if (memcmp(hdr + 0x20, SAT_PRODUCT, sizeof SAT_PRODUCT - 1)) {
#ifdef SAT_REGION_LABEL
        return port_media_mismatch(detected, SAT_REGION_LABEL);
#else
        char supported[] = "Saturn product " SAT_PRODUCT;
        size_t end = sizeof supported - 1;
        while (end && supported[end-1] == ' ') supported[--end] = 0;
        return port_media_mismatch(detected, supported);
#endif
    }
#endif
    int code = sat_image_from_disc(buf, n, why, sizeof why);
    if (code == 5) {
        port_log("media: %s\n", why);
#if defined SAT_REGION_LABEL
        return port_media_mismatch(detected, SAT_REGION_LABEL);
#elif defined SAT_IMAGE_SHA256
        char supported[96];
        snprintf(supported, sizeof supported, "the revision with code SHA-256 starting %.16s", SAT_IMAGE_SHA256);
        return port_media_mismatch(detected, supported);
#endif
    }
    if (code > 0) return port_media_fail(code, "%s: %s", cue, why);
    return 0; /* no image_files leaves *buf NULL */
}

int console_check_image(const char *image)
{
    u8 *buf = NULL;
    u32 n;
    int code = verified_disc(image, &buf, &n);
    free(buf);
    return code;
}

int sat_load_verified_image(const char *cue, const char *path, int explicit_image, u8 **buf, u32 *n, char *what, size_t cap)
{
    if (*cue) {
        int code = verified_disc(cue, buf, n);
        if (code) return code;
        if (*buf && !explicit_image) {
            snprintf(what, cap, "built from the disc %s", cue);
            return 0;
        }
        free(*buf);
    }
    *buf = NULL;
    FILE *f = port_fopen(path, "rb");
    if (!f) return port_media_fail(4, "Cannot open the code image %s.", path);
    long len = fseek(f, 0, SEEK_END) ? -1 : ftell(f);
    if (len > 0 && len <= 0x100000 && !fseek(f, 0, SEEK_SET)) *buf = malloc((size_t)len);
    int ok = *buf && fread(*buf, 1, (size_t)len, f) == (size_t)len;
    fclose(f);
    if (!ok) {
        free(*buf);
        return port_media_fail(4, "Cannot read a work RAM image from %s.", path);
    }
    *n = (u32)len;
#ifdef SAT_IMAGE_SHA256
    char hash[65];
    if (!port_sha256_hex(*buf, *n, hash) || strcmp(hash, SAT_IMAGE_SHA256)) {
        free(*buf);
        if (!hash[0]) return port_media_fail(1, "Cannot hash %s.", path);
        return port_media_fail(5, "%s has SHA-256 %.16s... but %s requires %.16s...", path, hash, SAT_GAME_NAME, SAT_IMAGE_SHA256);
    }
#endif
    snprintf(what, cap, "%s", path);
    return 0;
}
