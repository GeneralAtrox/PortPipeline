/* Shared scene dumps, F9 and scripted capture (scene_dump.h).
 * Options: --scene-dump-at V (a dump at vertical blank V), --scene-dir DIR (where; default scene_dumps in the data
 * folder), --stop-at V (exit, code 0, once the frame at vertical blank V is presented and dumped: replays),
 * --watch-ram, --poke-ram (scene_poke.c),
 * --scene-state off (no save state with a dump),
 * --scene-zip on|off (one .zip to send, scene_bundle.h; default on), --scene-keep-loose auto|on|off (the dump's own files
 * beside it; auto: only for a check run or a given --scene-dir), --scene-clipboard both|text|file (what is copied).
 *
 * A dump goes through SD_ARMED (asked for), SD_WAIT_STATE (its save state waits for a safe point) and SD_WAIT_FCAP (the
 * frame after it is recorded draw by draw), then its bundle is packed on a thread of its own (scene_bundle.c). The sound
 * and the long ticks are copied first of all, before the dump holds the sound and stalls the game itself.
 *
 * The dump's save state (U142, base/save_state.h): a dump first asks for <id>.state, written compressed at the kit's next
 * safe point, then dumps the next frame presented, so loading the state and running to that vertical blank shows the
 * dumped frame again. A kit without states (no provider, a build without save_state_slots.c), Game > Save states off,
 * --scene-state off, or no safe point in SCENE_STATE_WAIT blanks: the dump is taken without one and says why. The state
 * is evidence for the fix: the card that closes the dump's U entry deletes it (tools/scene_dump_states.py --delete). */
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <windows.h>
#include "base.h"
#include "console.h"
#include "frame_capture.h"
#include "host.h"
#include "scene_host.h"
#include "scene_json.h"
#include "netplay_ui.h"
#include "session.h"
#include "play_stats.h"
#include "frame_diag.h"
#include "rewind.h"
#include "qa_force.h"
#include "qa_trace.h"
#include "qa_step.h"
#include "live_agent_ipc.h"
#include "scene_dump_doc.h"
#include "scrub_pick.h"
#include "rewind_preview.h"
#include "scene_take.h"
#include "frame_present.h"

#define SCENE_STATE_WAIT 60u /* vertical blanks a dump waits for its state's safe point */

/* base/save_state.h: a build without save_state_slots.c takes these (no state with a dump) */
int save_state_file_request(const char *path), save_state_file_status(u32 *vblank, u32 *bytes);
void save_state_file_cancel(void);
int scene_state_none_request(const char *path) { (void)path; return 0; }
int scene_state_none_status(u32 *vblank, u32 *bytes) { (void)vblank; (void)bytes; return -2; } void scene_state_none_cancel(void) {}
#if defined(_M_IX86)
#pragma comment(linker, "/alternatename:_save_state_file_request=_scene_state_none_request")
#pragma comment(linker, "/alternatename:_save_state_file_status=_scene_state_none_status")
#pragma comment(linker, "/alternatename:_save_state_file_cancel=_scene_state_none_cancel")
#else
#pragma comment(linker, "/alternatename:save_state_file_request=scene_state_none_request")
#pragma comment(linker, "/alternatename:save_state_file_status=scene_state_none_status")
#pragma comment(linker, "/alternatename:save_state_file_cancel=scene_state_none_cancel")
#endif

void host_notice(const char *utf8);
int gfx_try_lock(void);
void gfx_unlock(void);

enum { SD_IDLE, SD_ARMED, SD_WAIT_STATE, SD_WAIT_FCAP };
static volatile LONG g_state;
static int g_state_off;              /* --scene-state off */
static u32 g_at, g_stop, g_wait_vb;
static DWORD g_thread;               /* the game's: scene_dump_poll runs there */
static clock_t g_wait_t0;

int scene_dump_option(const char *arg, const char *value)
{
    if (qa_step_option(arg, value) || live_agent_option(arg, value)) return 2;
    if (!value) return 0;
    if (qa_trace_option(arg, value) || qa_force_option(arg, value)) return 2;
    if (!strcmp(arg, "--netplay-shot")) { np_ui_capture(value); return 2; }
    if (rewind_option(arg, value)) return 2;
    if (!strcmp(arg, "--scene-dump-at")) g_at = (u32)strtoul(value, NULL, 10);
    else if (!strcmp(arg, "--stop-at")) g_stop = (u32)strtoul(value, NULL, 10);
    else if (!strcmp(arg, "--scene-state")) g_state_off = !strcmp(value, "off");
    else return take_option(arg, value) ? 2 : scene_poke_option(arg, value);
    return 2;
}

/* A frame of the Scrubber's: the sound that was playing up to it, if that is recent enough to be kept. */
static void trim_sound(const FrameInfo *hist)
{
    const FrameInfo *now = frame_history(0, NULL);
    u64 back = now && now->time_ms > hist->time_ms ? now->time_ms - hist->time_ms : 0;
    u64 cut = back * g_take.shot.rate / 1000u;
    g_take.shot.frames = cut < g_take.shot.frames ? g_take.shot.frames - (u32)cut : 0;
}

static int dump(u32 frame, DumpState *st, clock_t t0, int age)
{
    char path[PATH_CAP], picture[PATH_CAP], header[1024];
    const FrameInfo *hist = frame_history(age, NULL);
    u32 vb = hist ? rewind_preview_vblank(age) : port_vblank_count(); /* the Scrubber may show a frame beside the sample */
    Json j = {0};
    int rec = 0, bmp, pick = scrub_pick_has_frame();
    SceneBundle *b = g_take.no_zip ? NULL : bundle_begin(hist ? BUNDLE_HISTORY : BUNDLE_LIVE, g_take.folder, g_take.stamp, vb, frame);
    port_log_flush();
    sprintf_s(picture, sizeof picture, "%s.bmp", g_take.base);
    sprintf_s(path, sizeof path, "%s.ptrec", g_take.base);
    sprintf_s(header, sizeof header, "%s\nframe %u vblank %u\n", port_console.version, frame, vb);
    if (hist) {
        trim_sound(hist);
        bmp = frame_history_save(age, picture, path, header, &rec);
        if (rewind_preview_native(age)) take_pick_pictures(g_take.base, picture, &bmp);
        else pick = 0;
    } else {
        bmp = console_capture_bmp(picture);
        rec = session_write(path, header);
        take_pick_pictures(g_take.base, picture, &bmp); /* --scrub-at with an immediate dump (fixed clock, replays) */
    }
    sprintf_s(path, sizeof path, "%s_replay", g_take.base);
    if (rec && !g_take.staging[0]) scene_make_dir(path);
    st->zip = b ? bundle_path(b) : NULL, st->packed_only = g_take.staging[0] != 0, st->hitch = &g_take.hitch, st->sound = &g_take.shot;
    if (hist) bundle_cap(b, CAP_FRAME, "history_scrub");
    else if (!(port_console.flags & PORT_CONSOLE_FCAP)) bundle_cap(b, CAP_FRAME, "unsupported_console");
    else {
        sprintf_s(path, sizeof path, "%s_frame", g_take.base);
        if (scene_make_dir(path)) fcap_arm(path);
        st->frame = g_fcap_on;
        bundle_cap(b, CAP_FRAME, g_fcap_on ? "captured" : "failed");
    }
    bundle_cap(b, CAP_PIXEL, pick ? "captured" : "not_applicable");
    frame_history_fields(age);
    scene_dump_document(&j, g_take.base, frame, bmp, rec, st, age);
    frame_history_fields(-1);
    int written = take_doc(&j, path), skip = host_headless(), clip = 0;
    if (b) {
        take_gather(b, &j, st, vb, frame, bmp, rec);
        if (st->frame) {
            char dir[PATH_CAP + 16];
            sprintf_s(dir, sizeof dir, "%s_frame", g_take.base);
            bundle_frame(b, dir);
        }
        g_take.clip = skip ? NULL : scene_prompt_clip(&j, st, vb, frame);
    } else clip = !skip && scene_prompt(&j, path);
    port_log("scene: dumped %s at frame %u (vertical blank %u)%s%s%s; save state: %s%s, %.0f ms from the request\n", path, frame, vb,
             skip ? ", clipboard skipped (headless)" : b ? ", its bundle next" : clip ? ", copied to the clipboard" : ", NOT copied to the clipboard",
             bmp ? "" : ", no frame image", rec ? "" : ", no session recording", st->have ? "written" : "none, ",
             st->have ? "" : st->why ? st->why : "", (double)(clock() - t0) * 1000.0 / CLOCKS_PER_SEC);
    free(j.p);
    InterlockedExchangePointer((void *volatile *)&g_take.bundle, b);
    if (b && hist) return take_pack(1) && written && bmp;
    return written && (skip || clip || b) && bmp;
}

/* No safe point is guaranteed while the host owns the UI, and a room may still be waiting at tick zero: no save state and
 * no guest values. The full picture and the input only when the game is stopped on this very thread. */
static void dump_paused(void)
{
    char path[PATH_CAP] = "", picture[PATH_CAP] = "", header[1024];
    u32 frame = 0, size = 0, vb = port_vblank_count();
    int paused = host_scene_paused(), still = paused && GetCurrentThreadId() == g_thread, rec = 0, bmp = 0;
    Json j = {0};
    if (!take_base()) return;
    port_log_flush();
    SceneBundle *b = g_take.no_zip ? NULL : bundle_begin(BUNDLE_PAUSED, g_take.folder, g_take.stamp, vb, 0);
    DumpState st = {.why = "a menu is open", .cap = "paused_immediate", .zip = b ? bundle_path(b) : NULL,
                    .packed_only = g_take.staging[0] != 0, .hitch = &g_take.hitch, .sound = &g_take.shot};
    sprintf_s(picture, sizeof picture, "%s.bmp", g_take.base);
    bmp = frame_diag_latest(picture, &frame);
    if (still && gfx_try_lock()) {
        if (console_capture_bmp(picture)) bmp = 1;
        take_pick_pictures(g_take.base, picture, &bmp);
        gfx_unlock();
    }
    if (still) {
        sprintf_s(path, sizeof path, "%s.ptrec", g_take.base);
        sprintf_s(header, sizeof header, "%s\nframe %u vblank %u\n", port_console.version, frame, vb);
        rec = session_write(path, header);
    }
    json_put(&j, "{\n  \"format\":\"dcport_scene_dump_v1\",\"schema_rev\":" SCENE_DUMP_SCHEMA_REV_TEXT ",\"task\":");
    json_str(&j, port_console.game, 128);
    json_put(&j, ",\"problem\":\"\"");
    frame_diag_json(&j, -1, NULL);
    scrub_pick_write_json(&j, 0, 0);
    json_put(&j, ",\n  \"how_to_reach\":[\"Open the indicated menu or pause during play.\"]");
    scene_dump_bundle_json(&j, &st, bmp, rec);
    json_put(&j, ",\n  \"scene\":{");
    json_f(&j, "\"vblank\":%u,\"paused\":%s,\"online_menu\":%s},\n  \"capture\":{\"json\":", vb, paused ? "true" : "false",
           np_ui_wanted() ? "true" : "false");
    sprintf_s(path, sizeof path, "%s.json", g_take.base);
    json_str(&j, st.packed_only ? "" : path, PATH_CAP);
    json_put(&j, ",\"screenshot\":");
    json_str(&j, bmp && !st.packed_only ? picture : "", PATH_CAP);
    json_f(&j, ",\"screenshot_frame\":%u},\n  \"host\":{\"log_tail\":[", frame);
    char *tail = scene_read_file(port_log_path(), 768, &size);
    if (tail) {
        char *start = size == 768 ? strchr(tail, '\n') : NULL;
        json_str(&j, start && start[1] ? start + 1 : tail, size);
        free(tail);
    }
    json_put(&j, "]}");
    scene_netplay_json(&j);
    int written = take_doc(&j, path), clip = 0;
    if (b) {
        bundle_cap(b, CAP_FRAME, "paused_immediate");
        if (still && scrub_pick_has_frame()) bundle_cap(b, CAP_PIXEL, "captured");
        take_gather(b, &j, &st, vb, frame, bmp, rec);
        if (!rec) bundle_cap(b, CAP_INPUT, "paused_immediate");
        g_take.clip = host_headless() ? NULL : scene_prompt_clip(&j, &st, vb, frame);
    } else clip = !host_headless() && scene_prompt(&j, path);
    port_log("scene: immediate dump %s at vblank %u, %s, %s\n", path, vb, written ? "written" : "write failed",
             b ? "its bundle next" : clip ? "copied to the clipboard" : "clipboard unavailable");
    free(j.p);
    InterlockedExchangePointer((void *volatile *)&g_take.bundle, b);
    take_pack(0);
}

void scene_dump_request(void)
{
    int now = host_scene_paused() || np_ui_wanted();
    if (now) InterlockedCompareExchange(&g_state, SD_IDLE, SD_ARMED); /* asked for, then a menu opened: taken here instead */
    if (g_state != SD_IDLE || bundle_busy()) {
        port_log("scene: a capture is already in progress\n");
        host_notice("Still saving the last agent bundle");
        return;
    }
    play_stats_capture(1);
    if (!now) {
        InterlockedExchange(&g_state, SD_ARMED);
        return;
    }
    take_freeze();
    dump_paused();
    play_stats_capture(g_fcap_on);
}

int scene_history_dump(int age)
{
    const FrameInfo *p = frame_history(age, NULL);
    DumpState st = {.why = "scrub history", .cap = "history_scrub"};
    if (g_state != SD_IDLE || bundle_busy()) {
        port_log("scene: a capture is already in progress\n");
        return 0;
    }
    play_stats_capture(1);
    take_freeze();
    int ok = p && take_base() && dump(p->frame, &st, clock(), age);
    play_stats_capture(g_fcap_on);
    return ok;
}

/* The run ends (game_log_end.c, or main returned): what waits is packed now, and the packing thread gets to finish. A crash
 * leaves all that alone: its stopped screen, a fresh process, makes the crash's own bundle. */
void scene_dump_shutdown(int code)
{
    static volatile LONG once;
    if (code == 3 || InterlockedExchange(&once, 1)) return;
    if (g_take.bundle) {
        if (g_fcap_on) {
            if (!code && GetCurrentThreadId() == g_thread) fcap_frame_end(port_vblank_count());
            bundle_cap(g_take.bundle, CAP_FRAME, "partial_exit");
        }
        take_pack(1);
    }
    bundle_wait(10000);
}

int scene_dump_stop_due(void) { return g_stop && port_vblank_count() >= g_stop; }
int scene_dump_pending(void) { return g_at || g_state == SD_ARMED || g_state == SD_WAIT_STATE; }
/* Kamui 1 can render before its flip waits for the next vertical blank.
 * Keep that render intact through the wait and the scheduled readback. */
int scene_dump_due(void) { return g_state == SD_ARMED || (g_at && port_vblank_count() >= g_at - 1u); }

static void capture(u32 frame, DumpState *st)
{
    dump(frame, st, g_wait_t0, -1);
    InterlockedExchange(&g_state, SD_WAIT_FCAP); /* passes at once when no frame is being recorded */
}

/* The sound and the ticks are kept, the sound is held (silence, not a dry queue), and the state is asked for. */
static void begin(u32 frame)
{
    char path[PATH_CAP + 16];
    take_freeze();
    audio_hold(AUDIO_CAPTURE, 1);
    g_wait_t0 = clock();
    if (!take_base()) {
        InterlockedExchange(&g_state, SD_IDLE);
        return;
    }
    sprintf_s(path, sizeof path, "%s.state", g_take.base);
    if (!g_state_off && !np_current() && save_state_file_request(path)) {
        g_wait_vb = port_vblank_count();
        InterlockedExchange(&g_state, SD_WAIT_STATE);
        return;
    }
    DumpState st = {.why = np_current() ? "online play" : g_state_off ? "--scene-state off" : "this build or its settings take no save states",
                    .cap = np_current() ? "not_applicable" : g_state_off ? "disabled_by_flag" : "unsupported_console"};
    capture(frame, &st);
}

static void wait_state(u32 frame)
{
    DumpState st = {0};
    int s = save_state_file_status(&st.vblank, &st.bytes);
    if (s == 1) st.have = 1;
    else if (s < 0 || port_vblank_count() - g_wait_vb >= SCENE_STATE_WAIT) {
        if (s == 0) save_state_file_cancel();
        st.why = s < 0 ? "the state could not be written: the log says why" : "no moment to write the state in 60 vertical blanks";
        st.cap = s < 0 ? "failed" : "timeout";
    } else return;
    capture(frame, &st);
}

void scene_dump_poll(u32 frame)
{
    g_thread = GetCurrentThreadId();
    if (g_at && port_vblank_count() >= g_at && !InterlockedCompareExchange(&g_state, SD_ARMED, SD_IDLE)) {
        play_stats_capture(1);
        g_at = 0;
    }
    qa_force_poll(port_vblank_count());
    qa_trace_poll(port_vblank_count());
    scene_poke_poll();
    if (g_fcap_on) fcap_frame_end(frame); /* a frame recorded since the last dump is written now (PORT_CONSOLE_FCAP only) */
    screenshot_poll();
    if (!frame_display && rewind_available(0)) frame_display = &live_display;
    frame_diag_poll(frame);
    np_ui_capture_frame();
    scrub_pick_poll(port_vblank_count());
    rewind_frame();
    live_agent_poll(frame); /* --agent-tools: the frame tap and fail-safes; detached, a branch */
    qa_step_poll();
    if (g_state == SD_WAIT_FCAP && !g_fcap_on) { /* the frame after the dump is on the disk */
        take_pack(0);
        InterlockedExchange(&g_state, SD_IDLE);
    }
    if (g_state == SD_ARMED) begin(frame);
    if (g_state == SD_WAIT_STATE) wait_state(frame);
    if (g_state == SD_WAIT_FCAP && !g_fcap_on) { /* this console records none */
        take_pack(0);
        InterlockedExchange(&g_state, SD_IDLE);
    }
    if (g_state == SD_IDLE && !g_fcap_on) {
        audio_hold(AUDIO_CAPTURE, 0);
        if (play_stats_capturing()) play_stats_capture(0);
    }
    if (scene_dump_stop_due() && g_state == SD_IDLE && !g_fcap_on) port_exit("--stop-at reached", 0);
}
