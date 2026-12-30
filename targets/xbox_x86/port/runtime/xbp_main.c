/* Boot the XBE and pace the guest at Swap. Rewind and modal host work
 * rebase the clock without advancing guest deadlines or audio cursors. */
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "xbp.h"
#include "xbp_rewind_internal.h"
#include "xbp_d3d.h"
#include "console.h"
#include "region_guard.h"
#include "game_log.h"
#include "scene_dump.h"
#include "mod_support.h"
#include "session.h"
#include "save_state.h"
static int history;
#if __has_include("rewind.h")
#include "frame_diag.h"
#include "rewind.h"
static int rewind_safe(void) { return !rw_hdd_busy(); }
static const ConsoleRewindOps xbox_history = {.safe = rewind_safe, .step_back = xbp_rewind_step_back,
                                              .seek = rw_seek, .clock_ms = rw_clock_ms};
#endif
#include "play_stats.h"
#include "present.h"
#include "present_cpu.h"
#include "host.h"
#include "base.h"
#include "frame_capture.h"
#include "draw_split.h"
#include "native_game.h"
#include "xbp_dsound.h"
#include "audio_stems.h"
#include "qa_export.h"
#include "xbp_hook.h"
#include "xbp_local.h"
#include "port_addon.h"
#include "xbp_display.h"
#include "xbp_net.h"
#include "xbp_pace_kit.h"
#ifdef XBP_PGO_GEN
int __llvm_profile_write_file(void);
#endif
char xbp_disc_digest[65];
void (*xbp_addons_ready)(void);
void (*xbp_nx_report_hook)(void), (*xbp_nm_report_hook)(void); /* set by xbp_nx.c, xbp_nm.c when built */
static u32 s_frames;
static u64 clock_offset, system_offset;
static DWORD s_t0;
static u32 s_swap_blanks; /* zero until the picture is ready */
int xbp_deterministic_clock;
u32 xbp_frame_number(void) { return s_frames; }
/* The machine's clock in ms: the computer's, ahead or behind by fast forward and Game speed (as fast as it goes: 16x) */
u64 rw_clock_ms(void) { return rw_clock_us() / 1000u; }
u64 rw_clock_us(void) /* xbp_now_us (xbp_rate_toggle.h); its whole ms are rw_clock_ms's exactly */
{
    static PortSpeedClock clk;
    static LARGE_INTEGER hz;
    LARGE_INTEGER t;
    u32 speed = port_speed();
    s64 us;
    if (xbp_deterministic_clock) return *host_virt_ptr() / VIRT_HZ * 1000000u + *host_virt_ptr() % VIRT_HZ * 1000000u / VIRT_HZ;
    if (!hz.QuadPart) QueryPerformanceFrequency(&hz);
    QueryPerformanceCounter(&t);
    us = t.QuadPart / hz.QuadPart * 1000000 + t.QuadPart % hz.QuadPart * 1000000 / hz.QuadPart;
    return (u64)port_speed_clock(&clk, us, speed == PORT_SPEED_FREE ? 16u : speed) - clock_offset * 1000u;
}
u64 rw_clock_system(void)
{
    FILETIME time;
    if (xbp_deterministic_clock)
        return 125911584000000000ull + *host_virt_ptr() * 10000000ull / VIRT_HZ; /* 2000-01-01 UTC at tick zero */
    GetSystemTimeAsFileTime(&time);
    return ((u64)time.dwHighDateTime << 32 | time.dwLowDateTime) - system_offset;
}
u64 xbp_now_ms(void)
{
    u64 ms = rw_clock_ms();
    return xbp_state_active > 0 && !xbp_deterministic_clock ? xbp_state_ms(ms) : ms;
}
u64 xbp_system_time(void)
{
    u64 t = rw_clock_system();
    if (xbp_state_active > 0 && !xbp_deterministic_clock) xbp_state_event(&t, sizeof t);
    return t;
}
void xbp_state_resume(u64 ms, u64 system)
{
    if (!xbp_deterministic_clock) {
        clock_offset += rw_clock_ms() - ms;
        system_offset += rw_clock_system() - system;
    }
}
/* The title's id as a GPU pack's game (a slug: letters, digits, - and _) */
static void pack_game(void)
{
    size_t n = 0;
    for (const char *p = xbp_game_id; *p && n + 1u < sizeof g_xbp_pack_game; p++)
        if ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (n && (*p == '-' || *p == '_')))
            g_xbp_pack_game[n++] = *p;
    if (n) g_xbp_pack_game[n] = 0;
}

static void report(void)
{
    xbp_call_report();
    xbp_kernel_report();
    xbp_hle_report();
    xbp_d3d_report();
    xbp_dsound_report();
    xbp_libc_report();
    xbp_kmem_report();
    xbp_ksync_report();
    xbp_thread_report();
    xbp_kio_report();
    xbp_mem_report();
    if (xbp_nx_report_hook) xbp_nx_report_hook();
    if (xbp_nm_report_hook) xbp_nm_report_hook();
}

void port_exit(const char *why, int code)
{
    static LONG exiting;
    if (InterlockedExchange(&exiting, 1)) return;
    if (qa_export_on && !code) code = qa_export_end(code);
    if (code != 4 && code != 3) { xbp_net_shutdown(); xbp_state_end(); xbp_rewind_shutdown(); }
    if (code != 4) port_addons_shutdown(); /* watchdog cannot interrupt guest callbacks */
    port_log("EXIT: %s after %u frames, %u ms (code %d)\n", why, s_frames, GetTickCount() - s_t0, code);
    report();
    play_stats_report();
    pg_native_split_report();
    game_log_end(!strcmp(why, "the window was closed") ? "the window was closed by the user" : why, code, code != 0);
#ifdef XBP_PGO_GEN
    if (!code && __llvm_profile_write_file()) port_log("profile write failed\n");
#endif
    port_log_flush();
    game_log_exit(code);
}

void xbp_stop(const char *kind, const char *detail, u32 value)
{
    static LONG stopping;
    FILE *f = NULL;
    char p[600];
    if (InterlockedExchange(&stopping, 1)) Sleep(INFINITE); /* not the tick: the first stop names the run */
    port_log("STOP %s %08x %s\n", kind, value, detail);
    xbp_trace_dump();
    sprintf_s(p, sizeof p, "%s.stop", port_log_path());
    if (!fopen_s(&f, p, "w") && f) {
        fprintf(f, "%s %08x %s\n", kind, value, detail);
        fclose(f);
    }
    port_exit(kind, 3);
    ExitProcess(3);
}

static DWORD WINAPI watchdog(LPVOID p)
{
    Sleep((DWORD)(UINT_PTR)p * 1000u); /* not the tick: a watchdog */
    port_log("STOP timeout - the run was still going\n");
    xbp_trace_dump();
    port_exit("watchdog", 4);
    return 0;
}

/* Other guest threads run until one millisecond before the slot.
 * The host nap covers the remainder outside the recorded guest clock. */
static u64 s_last_swap, host_start, host_system;
/* Scrub blocks in scene_dump_poll, Pause in the present pump. Exclude
 * prolonged host waits from the guest clock and the next frame gap. */
static void host_boundary(int begin)
{
    if (host_fixed_clock() || xbp_state_loading || xbp_net_active()) { host_start = 0; return; }
    u64 now = rw_clock_ms(), system = rw_clock_system();
    if (!begin && host_start && system > host_system + 1000000u) { /* 100 ms */
        port_log("xbox: resuming after %llu ms in host UI at frame %u\n", (system - host_system) / 10000u, s_frames);
        play_stats_host_gap();
        xbp_audio_pause();
        xbp_state_resume(host_start, host_system);
        s_last_swap = 0;
    }
    host_start = begin ? now : 0, host_system = system;
}

static void pace_swap(void)
{
    static PortSpeedClock clock;
    u32 interval = g_xd.presentation_interval & 0x7FFFFFFFu;
    u32 blanks = xbp_rate_blanks(interval == 2u ? 2u : interval == 4u ? 3u : interval == 8u ? 4u : 1u);
    s_swap_blanks = blanks;
    play_stats_cadence(xbp_pace_hz / blanks);
    if (!host_fixed_clock() && !xbp_net_active()) xbp_pace_guest(blanks);
    else xbp_pace_guest_det(blanks);
    if (host_fixed_clock() || xbp_state_loading || xbp_net_active()) {
        s_last_swap = 0;
        if (!g_gfx.headless && !xbp_state_loading && xbp_net_seat() == 0) xbp_net_pace(blanks);
        return;
    }
    u64 span = xbp_span(s_frames, 1000000u, xbp_pace_hz, blanks);
    for (;;) {
        u32 speed = port_speed();
        if (speed == PORT_SPEED_FREE) { s_last_swap = 0; return; }
        u64 now = (u64)port_speed_clock(&clock, (s64)host_ticks(1000000u), speed);
        u64 due = s_last_swap + span;
        if (!s_last_swap || now >= due) { s_last_swap = !s_last_swap || now - due >= span ? now : due; return; }
        u32 pct = speed > 1u ? speed * 100u : port_game_speed_paced();
        u64 wait = (due - now) * 100u / (pct ? pct : 1u);
        xbp_swap_nap(now, due, span, wait > 10000u ? 10000u : wait);
    }
}
void xbp_make_end(void)
{
    play_stats_wait(1);
    pace_swap();
    host_boundary(1);
}

void xbp_tick_end(void)
{
    u32 frame = ++s_frames;
    if (!xbp_state_active && !xbp_deterministic_clock) xds_pump();
    if (!s_swap_blanks) xbp_make_end();
    u32 blanks = s_swap_blanks;
    s_swap_blanks = 0;
    host_boundary(0);
    xbp_skip_check(), play_stats_shown();
    xbp_late_tick();
    xbp_pace_frame(frame), xbp_rate_tick(frame), xbp_readout_tick(frame);
    xbp_disc_io_poll();
    if (!xbp_state_loading) {
        game_log_poll(frame);
        port_menu_pick_poll(frame);
        int tag, index;
        while (pg_native_menu_take(&tag, &index))
            if (!port_addons_pick(tag, index) && xbp_local.pick) xbp_local.pick(tag, index);
        host_boundary(1);
        scene_dump_poll(frame);
        fcap_poll_frame(frame);
        host_boundary(0);
    }
    if (host_fixed_clock() && !xbp_pace_tick_det(blanks) && !xbp_pace_tick_passed())
        for (u32 i = 0; i < blanks; i++) host_virt_to_tick();
    xbp_net_poll();
    if (!xbp_net_active() && !xbp_state_tick() && history) xbp_rewind_tick();
    play_stats_wait(0);
    if (g_draw_split && draw_split_on()) {
        draw_split_waited();
        gfx_lock();
        draw_split_frame();
        gfx_unlock();
    }
}

typedef struct KitRun {
    const char *media, *log, *audio_pcm;
    int extracted;
    unsigned seconds;
    int rewind;
} KitRun;

static int kit_option(const char *a, const char *v, KitRun *r)
{
    if (!v) return 0;
    if (!strcmp(a, "--root") || !strcmp(a, "--iso") || !strcmp(a, "--image") || !strcmp(a, "--disc")) {
        r->media = v;
        r->extracted = !strcmp(a, "--root");
    } else if (!strcmp(a, "--log")) r->log = v;
    else if (!strcmp(a, "--seconds")) r->seconds = (unsigned)atoi(v);
    else if (!strcmp(a, "--fixed-clock")) host_set_fixed_clock(atoi(v) != 0);
    else if (!strcmp(a, "--xbox-deterministic")) xbp_deterministic_clock = atoi(v) != 0;
    else if (!strcmp(a, "--xbox-rewind")) {
        r->rewind = atoi(v) ? 1 : -2;
        rewind_option("--rewind-60s", r->rewind > 0 ? "on" : "off");
    }
    else if (!strcmp(a, "--rewind-test")) r->rewind = rw_test_option(v) ? 2 : -1;
    else if (!strcmp(a, "--shot-frames")) xbp_shot_option(v);
    else if (!strcmp(a, "--audio-pcm")) r->audio_pcm = v;
    else if (!strcmp(a, "--xbox-rt-viewport")) xbp_viewport_keep = !strcmp(v, "keep");
    else if (!strcmp(a, "--fcap-pack")) return fcap_option(a, v);
    else if (!strncmp(a, "--dump-passes", 13) || !strncmp(a, "--qa-", 5)) return xbp_passes_option(a, v);
    else return 0;
    return 2;
}

static int boot(u8 *xbe, u32 size)
{
    int ok;
    xbp_kmem_reserve(0, xbp_image_base + xbp_image_size);
    xbp_kmem_reserve(XBP_KRES - XBP_STACK_SIZE, XBP_RAM_SIZE);
    xbp_kernel_init();
    ok = xbp_xbe_load(xbe, size);
    if (ok <= 0) return port_media_fail(5, "Cannot load default.xbe for %s.", xbp_game_name);
    xbp_kernel_tls(xbp_xbe.tls);
    xbp_hle_bind();
    return 0;
}

int port_main(int argc, char **argv)
{
    KitRun run = {.log = "xbox_port.log"};
    int rc, check = 0, audit = 0;
    xds_stems_begin();
    if (!MOD_REGISTER()) return 2;
    xbp_display_register();
    host_set_args(argc, argv), xbp_telemetry_begin();
    for (int i = 1, used; i < argc; i += used) {
        const char *o = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if ((used = qa_export_option(o, v)) != 0) { if (used < 0) return 2; continue; }
        if (!strcmp(o, "--headless") || !strncmp(o, "--lockstep", 10)) check = 1;
        if (!strcmp(o, "--xbox-display-audit")) { audit = 1; used = 1; continue; }
        if ((used = save_state_test_option(o, v)) != 0) { xbp_state_test = 1; continue; }
        used = mod_arg(o, v);
        if (!used) used = xbp_net_option(o, v);
        if (!used) used = audio_stems_option(o, v);
        if (!used) used = xbp_display_option(o, v);
        if (!used) used = port_addons_option(o, v);
        if (used < 0) return 2;
        if (used || (used = port_menu_pick_option(o, v)) != 0) continue;
        if ((used = pad_style_option(o, v)) != 0 || (used = xbp_pace_option(o, v)) != 0) { if (used < 0) return port_startup_error() ? 1 : 2; continue; }
        if ((used = input_live_option(o, v)) != 0) continue;
        if ((used = kit_option(o, v, &run)) == 0 && (used = input_option(o, v)) == 0 && (used = session_option(o, v)) == 0 &&
            (used = scene_dump_option(o, v)) == 0 && (used = game_log_option(o, v)) == 0 && (used = play_stats_option(o, v)) == 0 &&
            (used = host_window_option(o, v)) == 0 && (used = pace_option(o, v)) == 0 && (used = cpu_present_option(o, v)) == 0)
            used = 1;
    }
    if (audio_stems_finish() || port_addons_list_requested()) return 0;
    port_log_open(run.log);
    if (qa_export_on) xbp_deterministic_clock = 1;
    if (xbp_deterministic_clock) {
        host_set_fixed_clock(1);
        *host_virt_ptr() = VIRT_HZ; /* keep 0 and 1 ms available as the wait sentinels */
    }
    game_log_start();
    host_phangrade_start();
    s_t0 = GetTickCount();
    port_speed_allow(!host_fixed_clock()); /* fast forward and Game speed: a play run on the real clock */
    if (!run.media) return port_media_fail(4, "Supply an Xbox disc with --iso or an extracted directory with --root.");
    if (run.extracted) {
        DWORD attr = port_file_attributes(run.media);
        if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY))
            return port_media_fail(4, "Cannot open Xbox content directory %s.", run.media);
    }
    if ((g_gfx.headless || host_fixed_clock()) && !g_gfx.aspect_set) { /* checks stay at the game's own shape */
        g_gfx.aspect_set = 1;
        g_gfx.aspect = 4.0f / 3.0f;
    }
    u8 *xbe;
    u32 size;
    rc = xbp_verified_xbe(run.media, &xbe, &size);
    if (rc) { free(xbe); return rc; }
    if (!gfx_init_window_later()) return port_log("the base's Direct3D 11 device did not open\n"), 2;
    if (!xbp_mem_init() || !xbp_call_init()) return port_log("cannot set up guest memory or the call table\n"), 2;
    if ((rc = boot(xbe, size)) != 0) return rc;
    if (run.audio_pcm && !xds_pcm_open(run.audio_pcm)) return port_log("cannot open %s for PCM capture\n", run.audio_pcm), 2;
    if (!qa_export_begin(QA_XBOX, run.media, xbp_mem, XBP_RAM_SIZE, NULL)) return 2;
    pack_game(), xbp_menu_hide_start();
    xbp_rate_start(), native_c_start();
    /* --no-window is a silent play run. Check runs must also suppress explicit
     * CLI enables and recorded menu picks, which take priority over defaults. */
    if (audit && (check || !g_gfx.headless || !xbp_deterministic_clock || session_replaying())) return 2;
    if (!MOD_REQUESTED() && (check || (host_fixed_clock() && !audit))) port_addons_option("--addons", "off");
    port_addons_init(!check && !host_fixed_clock());
    if (xbp_addons_ready) xbp_addons_ready();
    port_log("addons: active %08x, guest hooks %u\n", port_addons_active_mask(), xbp_hook_count);
    if (run.rewind == -1 || (run.rewind > 0 && !xbp_rewind_init()))
        return port_log("rewind unavailable (test needs --headless and a positive start frame)\n"), 2;
#if __has_include("rewind.h")
    if ((xbp_state_test || (!check && !g_gfx.headless)) && xbp_rewind_init()) xbp_state_active = -1;
    history = rw_enabled && run.rewind != -2;
    static const ConsoleRewindOps disabled = {0};
    if (rw_enabled) console_rewind_ops = history ? &xbox_history : &disabled;
#endif
    if (run.seconds) CreateThread(NULL, 0, watchdog, (LPVOID)(UINT_PTR)run.seconds, 0, NULL);
    port_log("start %s (%s) at %08x on stack %08x: %u functions in the table\n", xbp_game_name, xbp_game_id, xbp_entry,
             XBP_STACK_TOP, xbp_fn_count);
    if (!xbp_net_init()) return port_log("Xbox netplay initialization failed\n"), 2;
    if (xbp_net_active()) xbp_net_poll();
    xbp_threads_run(xbp_entry);
    port_exit("every guest thread ended", 0);
    return 0;
}

void rw_main(RwState *s)
{
    if (xbp_relaunching) return;
    u64 now = rw_clock_ms(), system = rw_clock_system();
    xbp_state_cursor(s);
    RW(s_frames); RW(now); RW(system); rw_pace(s);
#if __has_include("rewind.h")
    SessionCursor cursor = {0};
    if (!s->load) session_cursor(&cursor);
    RW(cursor);
    if (s->load && s->slot != RW_BOOT) {
        session_truncate(&cursor);
        frame_diag_truncate(s_frames);
    }
#endif
    if (xbp_deterministic_clock) rw_virt(s);
    else if (s->load) xbp_state_resume(now, system);
}
