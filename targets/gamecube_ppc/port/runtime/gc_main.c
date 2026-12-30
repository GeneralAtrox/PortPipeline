/* The kit's start-up, called by the base's entry (base/host_main.cpp): --iso DISC with the log (--log) and the base's
 * options. It boots the disc as the IPL and apploader would (gc_dvd_boot), calls the DOL's entry point (__start, which
 * runs the SDK's init and the game's main) on the boot code's stack, and logs what ends the run. --seconds N ends it after
 * N seconds whatever the game is doing (0 or none: never, a play run). --shot-frames N,N,... saves those frames as PNGs
 * (gc_gx_shot.c).
 *
 * Nearest existing: targets/xbox360_ppc/port/runtime/xb_main.c (the same shape for an XEX image). */
#include "gc_rewind_internal.h"
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "gc_gx_fcap.h"
#include "gc_gx_xf_gpu.h"
#include "console.h"
#include "region_guard.h"
#include "game_log.h"
#include "scene_dump.h"
#include "save_state.h"
#include "session.h"
#include "play_stats.h"
#include "perf.h"
#include "present.h"
#include "present_cpu.h"
#include "host.h"
#include "port_addon.h"
#include "audio_stems.h"
#include "qa_export.h"
#include "gc_hook.h"
#include "gc_sim.h"
#include "gc_mod_config.h"
#include "gc_native_c.h"
#include "gc_extra_addons.h"
#ifdef GC_LUA_MODS
#include "lua_mods.h"
static int reload_allowed, reload_pending;
void gc_lua_capture(void) { reload_pending = reload_allowed; }
#endif
#include "gc_display_options.h"
#include "path_utf8.h"
int pg_native_menu_take(int *tag, int *index);

void gc_gx_report(void);
void gc_snd_report(void);
void gc_ai_wav_option(const char *path);
void gx_hash_option(const char *path);
static u32 s_frames, s_tick_start;

u32 gc_frame_number(void) { return s_frames; }

static void report(void)
{
    gc_call_report();
    gc_mem_report();
    gc_hw_report();
    gc_gx_report();
    gc_snd_report();
}

void port_exit(const char *why, int code)
{
    static LONG exiting;
    if (InterlockedExchange(&exiting, 1)) return;
    if (!gc_snapshot_close() && !code) code = 2;
    if (qa_export_on && !code) code = qa_export_end(code);
    port_log("EXIT: %s after %u vertical blanks (code %d)\n", why, s_frames, code);
    report();
    if (code == 0) { gx_xf_drop(); gc_rewind_shutdown(); }
    if (code != 4) port_addons_shutdown(); /* watchdog cannot interrupt guest callbacks safely */
    play_stats_report();
    game_log_end(!strcmp(why, "the window was closed") ? "the window was closed by the user" : why, code, code != 0);
    port_log_flush();
    game_log_exit(code);
}

/* A debugging run (GC_DUMP_MEM set): MEM1 as the stop left it, beside the log (delete it after) */
static void dump_mem(void)
{
    FILE *f = NULL;
    char p[600];
    if (!GetEnvironmentVariableA("GC_DUMP_MEM", NULL, 0)) return;
    sprintf_s(p, sizeof p, "%s.mem1", port_log_path());
    if (!fopen_s(&f, p, "wb") && f) {
        fwrite(gc_mem1, 1, GC_MEM1_SIZE, f);
        fclose(f);
    }
}

void gc_stop(const char *kind, const char *detail, u32 value)
{
    static LONG stopping;
    FILE *f = NULL;
    char p[600];
    if (InterlockedExchange(&stopping, 1)) Sleep(INFINITE); /* not the tick: the first stop names the run */
    port_log("STOP %s %08x %s\n", kind, value, detail);
    gc_trace_dump();
    sprintf_s(p, sizeof p, "%s.stop", port_log_path());
    if (!fopen_s(&f, p, "w") && f) {
        fprintf(f, "%s %08x\n", kind, value);
        fclose(f);
    }
    dump_mem();
    port_exit(kind, 3);
}

static DWORD WINAPI watchdog(LPVOID p)
{
    Sleep((DWORD)(UINT_PTR)p * 1000u); /* not the tick: a watchdog */
    port_log("STOP timeout - the run was still going\n");
    gc_trace_dump();
    dump_mem();
    port_exit("watchdog", 4);
    return 0;
}

/* A frame ends here (an EFB copy to the XFB): the base's per-frame work, then the wait for the next 1/60 s */
void gc_tick_end(void)
{
    u32 frame = ++s_frames;
    if (gc_state_busy()) {
        gc_si_sample();
        gc_state_tick();
        if (!gc_state_busy()) scene_dump_poll(frame);
        return;
    }
    u32 guest_end = g_perf_frames ? perf_now_us() : 0;
    static u32 last_rate = 1u;
    if (last_rate != port_speed_rate()) {
        last_rate = port_speed_rate();
        if (last_rate > 4u) port_log("vi: %u retraces at XFB %u, max speed\n", gc_vi_retraces(), frame);
        else port_log("vi: %u retraces at XFB %u, clock now %ux\n", gc_vi_retraces(), frame, last_rate);
    }
    port_speed_gen();
    game_log_poll(frame);
    port_menu_pick_poll(frame);
    gc_si_sample();
    int tag, index;
    while (pg_native_menu_take(&tag, &index)) port_addons_pick(tag, index);
    gc_rewind_proof(0);
    scene_dump_poll(frame);
    save_state_tick(frame);
#ifdef GC_LUA_MODS
    if (reload_pending) {
        reload_pending = 0;
        mod_reload();
    }
#endif
    gc_cadence_frame();
    play_stats_shown();
    if (g_perf_frames) {
        u32 parts[] = {guest_end - s_tick_start, perf_now_us() - guest_end};
        perf_tick(parts);
    }
    play_stats_wait(1);
    if (host_fixed_clock()) {
        /* The original kit advanced the host time by one VI per XFB even
         * when the game waited twice. Keep its native replay clock. */
        if (gc_sim_hz() == 30u) {
            u64 step = VIRT_HZ / 60u;
            host_virt_restore((*host_virt_ptr() / step + 1u) * step);
        } else host_virt_to_tick();
    }
    play_stats_wait(0);
    if (g_perf_on | g_perf_frames) {
        /* Headless and fixed-clock runs normally disable play_stats. */
        if (g_play_stats < 0) g_perf_tick++;
        if (g_perf_frames) s_tick_start = perf_now_us();
    }
    gc_rewind_tick();
}

typedef struct KitRun {
    const char *iso, *log, *card;
    unsigned seconds;
    int shots, hashes, rewind_test;
} KitRun;

static int kit_option(const char *a, const char *v, KitRun *r)
{
    if (!strcmp(a, "--card")) { r->card = v ? v : ""; return v ? 2 : 1; }
    if (!v) return 0;
    if (!strcmp(a, "--iso") || !strcmp(a, "--image") || !strcmp(a, "--disc")) r->iso = v;
    else if (!strcmp(a, "--log")) r->log = v;
    else if (!strcmp(a, "--seconds")) r->seconds = (unsigned)atoi(v);
    else if (!strcmp(a, "--fixed-clock")) host_set_fixed_clock(atoi(v) != 0);
    else if (!strcmp(a, "--rewind-test") || !strcmp(a, "--gc-rewind-test")) r->rewind_test = gc_rewind_option(v);
    else if (!strcmp(a, "--shot-frames")) r->shots = gx_shot_option(v);
    else if (!strcmp(a, "--dump-hashes")) r->hashes = 1, gx_hash_option(v);
    else if (!strcmp(a, "--audio-dump")) gc_ai_wav_option(v);
    else return 0;
    return 2;
}

int port_main(int argc, char **argv)
{
    KitRun run = {NULL, "gamecube_port.log", NULL, 0, 0, 0, 0};
    TcArgs a;
    int check = 0;
    /* host_main prepends defaults and saved settings to the original arguments. */
    int original;
    port_utf8_argv(&original);
    gc_stems_register();
    if (!gc_display_register()) {
        fputs("Cannot register GameCube display add-ons\n", stderr);
        return 2;
    }
    /* Append optional integrations after the stable display mask used by saves. */
    if (!gc_register_extra()) return 2;
#ifdef GC_LUA_MODS
    if (!port_addon_register(&lua_mods)) return 2;
#endif
    host_set_args(argc, argv), gc_telemetry_begin();
    for (int i = 1, used; i < argc; i += used) {
        const char *o = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(o, "--gx-xf")) {
            if (!v || (strcmp(v, "cpu") && strcmp(v, "gpu"))) {
                fputs("--gx-xf expects cpu or gpu\n", stderr);
                return 2;
            }
            gx_xf_gpu = !strcmp(v, "gpu");
            used = 2;
            continue;
        }
        used = gc_snapshot_option(o, v);
        if (!used) used = qa_export_option(o, v);
        if (used < 0) return 2;
        if (used) continue;
        if (!strncmp(o, "--lockstep", 10)) check = 1;
#ifdef GC_LUA_MODS
        if (!strcmp(o, "--mod")) {
            used = mod_option(v);
            if (used < 0) return 2;
            continue;
        }
#endif
        if ((used = save_state_test_option(o, v)) != 0) { gc_state_test = 1; continue; }
        used = audio_stems_option(o, v);
        if (!used) used = gc_sim_option(o, v);
        if (!used) used = gc_display_option(o, v, i <= argc - original);
        if (used < 0) return 2;
        if (used || (used = port_menu_pick_option(o, v)) != 0) continue;
        if ((used = input_live_option(o, v)) != 0) continue;
        if ((used = kit_option(o, v, &run)) == 0 && (used = input_option(o, v)) == 0 && (used = session_option(o, v)) == 0 &&
            (used = scene_dump_option(o, v)) == 0 && (used = game_log_option(o, v)) == 0 && (used = play_stats_option(o, v)) == 0 &&
            (used = host_window_option(o, v)) == 0 && (used = pace_option(o, v)) == 0 &&
            (used = cpu_present_option(o, v)) == 0)
            used = 1;
    }
    if (audio_stems_finish() || port_addons_list_requested()) return 0;
    port_log_open(run.log);
    game_log_start();
    host_phangrade_start();
    if (!run.iso) return port_media_fail(4, "Supply a GameCube ISO or CISO with --iso.");
    if ((g_gfx.headless || host_fixed_clock()) && !g_gfx.aspect_set) { /* checks stay at the game's own shape */
        g_gfx.aspect_set = 1;
        g_gfx.aspect = 4.0f / 3.0f;
    }
    int media_code = console_check_image(run.iso);
    if (media_code) return media_code;
    port_speed_allow(1);
    gx_pack_init();
    if (!gfx_init_window_later()) { /* headless: the device now; a play run's window opens with the first frame (gc_gx_efb.c) */
        port_log("the base's Direct3D 11 device did not open\n");
        port_log_flush();
        return 2;
    }
    if (!gc_mem_init() || !gc_call_init()) {
        port_log("cannot set up guest memory or the call tables\n");
        port_log_flush();
        return 2;
    }
    if (!gc_dvd_boot()) return port_media_fail(4, "Cannot load the executable or filesystem of %s.", run.iso);
    if (!qa_export_begin(QA_GC, gc_game_id, gc_mem1, GC_MEM1_SIZE, NULL)) return 2;
    if (!gc_snapshot_init()) return 2;
    gc_stems_boot();
    gc_thread_init();
    /* --no-window with a settings file is the base's windowless play mode.
     * --headless and fixed-clock checks never load player settings. */
    int play = !check && !host_fixed_clock() && (!g_gfx.headless || *port_settings_file());
    /* Explicit screenshot comparisons can exercise the display pass without a window.
     * Hash streams, lockstep, session replay and ordinary check runs stay native. */
    int allow_display = !check && !run.hashes && !session_replaying() &&
                    ((play && !input_scripted()) || (g_gfx.headless && run.shots));
    gc_display_allow(allow_display, !play && run.shots);
#ifdef GC_NATIVE_C /* the game's own C, already in the call table (tools/gc_native_c.py) */
    port_log("native_c: %u compiled native functions\n", GC_NATIVE_C);
    gc_native_c_init();
#endif
    port_addons_init(play);
#ifdef GC_LUA_MODS
    reload_allowed = play && !g_gfx.headless && !input_scripted() && !session_replaying() && mod_profile();
#endif
    /* Resolve isolated backing before the first explicit or lazy card mount. */
    if (run.card) {
        gc_card_option(run.card);
        if (!gc_exi_mount_card()) {
            port_addons_shutdown();
            port_log_flush();
            return 2;
        }
    }
    if (gc_sim_hz() > 30u) play_stats_cadence(gc_sim_hz());
    if (gc_sim_hz() > 30u) port_log("sim: %u ticks a second, %u retraces\n", gc_sim_hz(), gc_sim_vi_hz());
    port_log("addons: active %08x, guest hooks %u\n", port_addons_active_mask(), gc_hook_count);
    if (run.rewind_test < 0 || (run.rewind_test && (check || !gc_rewind_init()))) {
        port_log("gc rewind: unavailable or invalid --rewind-test FROM->TO (30-frame boundaries, up to the selected window)\n");
        port_log_flush();
        return 2;
    }
    if (!check && (play || gc_state_test) && (!run.rewind_test || gc_state_test) && gc_rewind_init()) {
        if (gc_state_test && !host_fixed_clock() && !gc_rewind_test_clock) gc_rewind_live_test = 1;
        gc_state_begin();
    }
    if (run.seconds) CreateThread(NULL, 0, watchdog, (LPVOID)(UINT_PTR)run.seconds, 0, NULL);
    memset(&a, 0, sizeof a);
    gc_sp = gc_stack_top;
    port_log("start %08x on stack %08x: %u functions in the tables\n", gc_entry, gc_sp, gc_fn_count);
    if (g_perf_on | g_perf_frames) {
        static const char *const parts[] = {"guest_gx", "frame_end"};
        gc_perf_init();
        perf_parts(parts, (int)_countof(parts));
        perf_thread(PERF_GAME);
        if (g_perf_frames) s_tick_start = perf_now_us();
    }
    (void)tc_call(gc_entry, &a);
    port_exit("the entry point returned", 0);
    return 0;
}

void gc_state_main(GcState *s)
{
    GC_FIELD(s_frames);
#ifdef GC_NATIVE_C
    if (s->load) gc_native_c_reset(); /* a rewind or a loaded state: native C's own statics are not in it */
#endif
}
