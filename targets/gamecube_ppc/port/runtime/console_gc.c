/* The GameCube kit's side of the port base (base/console.h): the identity, guest memory for the scene dump and the hooks
 * the base calls into the machine through. The rest of the machine is the other gc_*.c files.
 *
 * Nearest existing: targets/xbox360_ppc/port/runtime/console_x360.c (the same interface for the Xbox 360 kit). */
#include <windows.h>
#include <string.h>
#include "gc_gx_fcap.h"
#include "gc_gx_interp.h"
#include "gc_gx_dev.h"
#include <math.h>
#include "console.h"
#include "region_guard.h"
#include "scene_json.h"
#include "scene_dump.h"
#include "present.h"
#include "play_stats.h"
#include "gc_mod_config.h"
#ifdef GC_LUA_MODS
#include "lua_mods.h"
void gc_lua_capture(void);
#endif

const PortConsole port_console = {"gamecube", "GameCube", gc_game_name, "gamecube kit 0", 640u, 480u, 60u, PORT_CONSOLE_FCAP | PORT_CONSOLE_FPSCAP | PORT_CONSOLE_SPEED | PORT_CONSOLE_STATE_REPLAY, 2u,
                                  "the kit has no fixed-clock replay yet"};
const PortOptions port_console_options = {NULL, 0u};

u32 port_vblank_count(void) { return gc_frame_number(); }
int port_extra_drawing(void) { return gfx_on_present_thread(); }

/* A game that copies to the XFB every second retrace (Skies) shows 30 frames a second by design. The play summary would
 * score each of its gaps as a missed 60 fps slot, so it is told the game's own rate. A 60 fps game that falls behind also
 * takes two retraces a frame, and must keep its 60 fps bar: a frame counts as slow by design only if its work, the
 * host's sleeps left out, would have fitted in fewer retraces than it took. The rate changes after CADENCE_RUN frames
 * that agree. Nothing here reaches the guest. */
#define CADENCE_RUN 20u
static u32 s_cadence = 1;
u32 gc_cadence(void) { return s_cadence; }

void gc_cadence_frame(void)
{
    static u32 last_retrace, candidate, run;
    static u64 last_at, last_idle;
    LARGE_INTEGER t, f;
    if (host_fixed_clock()) return;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    u32 retrace = gc_vi_retraces(), took = retrace - last_retrace;
    u64 idle = gc_idle_ticks(), span = (u64)t.QuadPart - last_at, slept = idle - last_idle;
    int first = !last_at;
    last_retrace = retrace, last_at = (u64)t.QuadPart, last_idle = idle;
    if (first || port_speed_rate() != 1u || !took || took > 4u) { run = 0; return; }
    u64 work = span > slept ? span - slept : 0;
    if (took > 1u && work * 60u >= (took - 1u) * (u64)f.QuadPart) return; /* it could not have come sooner: no evidence */
    run = took == candidate ? run + 1u : 1u;
    candidate = took;
    if (run < CADENCE_RUN || s_cadence == took) return;
    s_cadence = took;
    play_stats_cadence(60u / took);
    port_log("gc: the game shows a frame every %u retrace(s), %u a second; the play summary counts late frames at that rate\n",
             took, 60u / took);
}

/* MEM1 is big-endian: a 2-, 4- or 8-byte scalar is handed over byte-reversed */
const u8 *console_guest_ptr(u32 addr, u32 size)
{
    static u8 scratch[8][16];
    static unsigned next;
    const u8 *p = gc_ram_read(addr, size);
    if (!p || !size || addr < 0x80000000u) return NULL;
    if (size != 2 && size != 4 && size != 8) return p;
    {
        u8 *out = scratch[next++ & 7];
        for (u32 i = 0; i < size; i++) out[i] = p[size - 1 - i];
        return out;
    }
}

/* The graphics registers as the renderer holds them (gc_gx.h): the raw words, with the few fields a reader asks for
 * first taken out. An XF float that is not a number is written as 0. */
static void gx_state(struct Json *j)
{
    const u32 *bp = g_gx.bp;
    json_f(j, ",\n    \"gx\": {\"genmode\": \"%06x\", \"textures\": %u, \"colors\": %u, \"tev_stages\": %u, \"zmode\": \"%06x\", \"cmode0\": \"%06x\", "
              "\"cmode1\": \"%06x\", \"pe_control\": \"%06x\", \"alpha_compare\": \"%06x\"",
           bp[0], bp[0] & 15u, bp[0] >> 4 & 7u, (bp[0] >> 10 & 15u) + 1u, bp[0x40], bp[0x41], bp[0x42], bp[0x43], bp[0xf3]);
    json_f(j, ",\n      \"efb_copy\": {\"source\": \"%06x\", \"size\": \"%06x\", \"dest\": \"%06x\", \"stride\": \"%06x\", \"trigger\": \"%06x\", \"copies\": %u}",
           bp[0x49], bp[0x4a], bp[0x4b], bp[0x4d], bp[0x52], gx_bp_count(0x52));
    json_put(j, ",\n      \"xf\": {\"viewport\": [");
    for (u32 i = 0x101a; i <= 0x1025; i++) {
        f32 v;
        memcpy(&v, &g_gx.xf[i], sizeof v);
        json_f(j, "%s%.6g", i == 0x101a ? "" : i == 0x1020 ? "], \"projection\": [" : ", ", isfinite(v) ? (double)v : 0.0);
    }
    json_f(j, "], \"projection_type\": %u}, \"palette_loads\": %u}", g_gx.xf[0x1026], gx_tlut_loads());
}

/* The register file's stored words: the display's timing, the command FIFO, the last ARAM transfer and disc read. */
static void machine_state(struct Json *j)
{
    u64 off;
    u32 mar, count, gaps, skips, dropped;
    int busy;
    gc_dvd_last(&off, &mar, &count, &busy);
    gc_ai_stats(&gaps, &skips, &dropped);
    json_f(j, ",\n    \"vi\": {\"retraces\": %u, \"xfb\": \"%08x\", \"timing\": \"%04x\", \"control\": \"%04x\"}", gc_vi_retraces(), gc_vi_xfb(),
           gc_reg(0x2000u, 2), gc_reg(0x2002u, 2));
    json_f(j, ",\n    \"fifo\": {\"status\": \"%04x\", \"control\": \"%04x\", \"high_mark\": \"%04x%04x\", \"low_mark\": \"%04x%04x\", \"distance\": \"%04x%04x\"}",
           gc_reg(0u, 2), gc_reg(2u, 2), gc_reg(0x2au, 2), gc_reg(0x28u, 2), gc_reg(0x2eu, 2), gc_reg(0x2cu, 2), gc_reg(0x32u, 2), gc_reg(0x30u, 2));
    json_f(j, ",\n    \"disc\": {\"offset\": %llu, \"to\": \"%08x\", \"bytes\": %u, \"busy\": %s}", off, mar, count, busy ? "true" : "false");
    json_f(j, ",\n    \"aram\": {\"main\": \"%08x\", \"aram\": \"%08x\", \"count\": \"%08x\"}", gc_reg(0x5020u, 4), gc_reg(0x5024u, 4), gc_reg(0x5028u, 4));
    json_f(j, ",\n    \"audio\": {\"device_gaps\": %u, \"late_groups\": %u, \"dropped_frames\": %u, \"dsp_frames\": %u, \"blocks_left\": %u}",
           gaps, skips, dropped, gc_dsp_frames(), gc_ai_blocks_left());
}

/* A frame's live numbers (base/console.h). */
static void telemetry(ConsoleTelemetry *t, struct Json *x)
{
    static u64 last;
    u64 draws, uploads;
    u32 gaps, skips, dropped;
    gx_submit_stats(&draws, &uploads);
    gc_ai_stats(&gaps, &skips, &dropped);
    t->draws_frame = draws - last, t->draws_total = last = draws, t->underruns = gaps;
    json_f(x, ",\"gx\":{\"vertex_uploads\":%llu,\"efb_copies\":%u,\"textures_made\":%u,\"palette_loads\":%u},\"ai\":{\"late\":%u,\"dropped\":%u}",
           uploads, gx_bp_count(0x52), gx_surfaces_made(), gx_tlut_loads(), skips, dropped);
}
void gc_telemetry_begin(void) { console_telemetry = telemetry; }

void console_scene_extra(struct Json *j)
{
    json_f(j, ",\n    \"frame\": {\"number\": %u}", gc_frame_number());
    gx_state(j);
    machine_state(j);
#ifdef GC_LUA_MODS
    /* F9 and the equivalent menu action share the base's scene request. Reload after capture. */
    if (mod_profile()) gc_lua_capture();
#endif
}

void console_replay_args(struct Json *j, int after)
{
    if (!after) scene_carry(j, "--iso", 1);
#ifdef GC_LUA_MODS
    if (!after && mod_profile()) scene_carry(j, "--mod", 1);
#endif
}

int console_capture_bmp(const char *path) { return gx_capture_bmp(path); }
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
    v->interp = extra_interp();
}

void console_watch(u32 word, u32 tick) { (void)word, (void)tick; }

int console_poke(u32 addr, u8 value)
{
    u8 *p = addr >= 0x80000000u ? gc_ram(addr, 1) : NULL;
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

/* The GameCube controller's buttons, each assignable (Input > Controls); the extra host buttons start unassigned */
static const PortAction k_actions[] = {{"A", "A"},   {"B", "B"},       {"X", "X"},         {"Y", "Y"},         {"START", "START"},
                                       {"Z", "RB"},  {"L", "LT"},      {"R", "RT"},        {"UP", "UP"},       {"DOWN", "DOWN"},
                                       {"LEFT", "LEFT"}, {"RIGHT", "RIGHT"}};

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

extern const u32 gc_disc_revision;

int console_check_image(const char *image)
{
    int code = gc_dvd_open(image);
    if (code) return code;
    const u8 *hdr = gc_disc_header();
    char detected[96], supported[96];
    port_desc_gc_hdr(hdr, 0x440, detected, sizeof detected);
    if (strlen(gc_game_id) != 6 || memcmp(hdr, gc_game_id, 6) || hdr[7] != gc_disc_revision) {
        snprintf(supported, sizeof supported, "%s revision %u", gc_game_id, gc_disc_revision);
        return port_media_mismatch(detected, supported);
    }
    return gc_verify_dols(detected);
}

int console_present_option(const char *arg, const char *value)
{
    return fcap_option(arg, value);
}
void console_present_over(void *back_buffer) { (void)back_buffer; }
void console_present_release(void) {}
/* In-between frames: --present and --fps, and the menu's cap (gc_gx_interp.c). The next XFB copy takes a change up: it
 * starts the thread that shows them (gc_gx_present.c) the first time a live run has room for one. */
void extra_set_interp(int on) { gx_interp_set(on); }
int extra_interp(void) { return gx_interp_wanted(); }
void extra_set_fps(unsigned fps) { gx_interp_set_fps(fps); }
unsigned extra_fps(void) { return gx_interp_fps(); }
