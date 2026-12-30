/* The historical preview's state machine (rewind_preview.h). It holds no machine state itself: the console saves and
 * restores that, and session_preview.c turns the live recording into the replay's inputs.
 * Nearest existing: rewind.c - its restore makes the checkpoint the new present and drops everything after it. */
#include <string.h>
#include <windows.h>
#include "rewind_preview.h"
#include "rewind.h"
#include "frame_diag.h"
#include "play_stats.h"
#include "scrub_pick.h"
#include "session.h"

enum { SETTLE_MS = 150, SPARE_BLANKS = 32, REPLAY_MS = 20000 };

const ConsoleScrubOps *console_scrub_ops;
int g_audio_preview_mute;

static struct {
    int active, seeking, landed, passed, near_target, paused;
    u32 wanted, target, from, ticks;
    u32 pick_vb;
    f32 pick_x, pick_y;
    u32 shown, before, last;  /* the rebuilt frame's blank, and those of the frames presented before it */
    u32 step_from;            /* a -1f from this blank: the frame found must be earlier */
    u32 refused;              /* the last blank that could not be rebuilt */
    ULONGLONG began;
    const char *failed, *note, *shot;
    int shot_open;
} g;
static struct { int age; u32 vb; } chosen = {-1, 0};
static struct { u32 vb; ULONGLONG since; } resting;

int rewind_preview_supported(void)
{
    u64 oldest, newest;
    return console_scrub_ops && rewind_available(1) && console_scrub_ops->preview_bounds(&oldest, &newest) != 0;
}

int rewind_preview_reaches(u32 vb)
{
    u64 oldest, newest;
    return console_scrub_ops && rewind_available(1) && console_scrub_ops->preview_bounds(&oldest, &newest) != 0 &&
           vb >= oldest + REWIND_PREVIEW_LEAD && vb <= newest;
}

int rewind_preview_pending(void) { return g.wanted != 0; }
u32 rewind_preview_opens_at(void) { return g.shown ? g.shown : g.refused; }
const char *rewind_preview_note(void) { return g.note ? g.note : ""; }
u32 rewind_preview_target(void) { return g.seeking && !g.landed ? g.target : 0; }
void rewind_preview_from_pause(void) { g.paused = 1; }

void rewind_preview_request(u32 vb)
{
    if (!rewind_preview_reaches(vb)) return;
    g.wanted = vb;
    g.step_from = 0;
}

void rewind_preview_pick(u32 vb, f32 x, f32 y)
{
    rewind_preview_request(vb);
    if (g.wanted == vb) g.pick_vb = vb, g.pick_x = x, g.pick_y = y;
}

void rewind_preview_step(u32 vb, int dir)
{
    /* A 30 fps game shows a frame every second blank. The replay notes the frame before the one it lands on. */
    u32 to = dir > 0 ? vb + 1u : g.active && vb == g.shown && g.before ? g.before : vb - 1u;
    rewind_preview_request(to);
    if (g.wanted && dir < 0) g.step_from = vb;
}

void rewind_preview_settle(u32 vb)
{
    ULONGLONG now = GetTickCount64();
    if (resting.vb != vb) resting.vb = vb, resting.since = now;
    else if (now - resting.since >= SETTLE_MS && vb != g.refused && !g.wanted) rewind_preview_request(vb);
}

void rewind_preview_select(int age, u32 vb) { chosen.age = age, chosen.vb = vb; }

u32 rewind_preview_vblank(int age)
{
    const FrameInfo *f = frame_history(age, NULL);
    return chosen.vb && chosen.age == age ? chosen.vb : f ? f->vb : 0;
}

int rewind_preview_native(int age)
{
    const FrameInfo *f = frame_history(age, NULL);
    if (!f || !scrub_pick_has_frame() || (age && f->visual_only)) return 0;
    if (g.active) return g.shown && rewind_preview_vblank(age) == g.shown;
    return !age && rewind_preview_vblank(age) == f->vb;
}

int rewind_preview_shot(const char *path)
{
    int age = scrub_pick_shot_age();
    const FrameInfo *f = age > 0 ? frame_history(age, NULL) : NULL;
    if (f) rewind_preview_request(f->vb);
    if (!g.wanted) return 0;
    g.shot = path;
    g.shot_open = 1;
    return 1;
}

void rewind_preview_fail(const char *why)
{
    if (!g.failed) g.failed = why;
}

int rewind_preview_skip_draw(void) { return g_scrub_replaying && g.seeking && !g.near_target; }

/* The frame after the one shown was already drawn before the game parked, so it has no draw ids: +1f must replay it. */
void rewind_preview_unarmed(void)
{
    if (g.landed) g.passed = 1;
}

void rewind_preview_frame(u32 vb)
{
    if (!g.seeking || g.landed) return;
    if (scrub_pick_failed()) {
        rewind_preview_fail("its draw ids could not be recorded");
        return;
    }
    if (vb >= g.target && !g_scrub_arm_next && scrub_pick_has_frame()) { /* an arm not taken: the recorded frame is an older one */
        g.landed = 1;
        g.shown = vb;
        g.before = g.last;
    } else if (g.near_target) g_scrub_arm_next = 1; /* not it: record the next one instead */
    g.last = vb;
}

static void come_near(void)
{
    if (g.near_target || port_vblank_count() + REWIND_PREVIEW_LEAD < g.target) return;
    g.near_target = 1;
    g_scrub_arm_next = 1;
}

static int begin(void)
{
    const ConsoleScrubOps *o = console_scrub_ops;
    play_stats_capture(1);
    g_audio_preview_mute = 1;
    if (o && rewind_available(1) && o->preview_begin()) {
        if (session_preview_begin()) return g.active = 1;
        o->preview_end(0);
    }
    port_log("scrub: the live game could not be set aside; older frames keep their thumbnails\n");
    g.refused = g.wanted;
    g.note = "This frame could not be rebuilt";
    g.wanted = 0;
    g_audio_preview_mute = 0;
    play_stats_capture(0);
    return 0;
}

static void give_up(const char *why)
{
    port_log("scrub: vertical blank %u was not rebuilt from %u: %s\n", g.target, g.from, why);
    g.refused = g.target;
    g.note = "This frame could not be rebuilt";
    g.seeking = g.landed = 0;
    g.shown = 0;
    g.passed = 1; /* the machine is anywhere: the next seek restores a checkpoint */
}

/* Puts the game at or before the wanted blank. From the frame shown to a slightly later one it just goes on. */
static int start(void)
{
    u32 at = port_vblank_count();
    int onward = g.shown && !g.passed && !g.failed && g.wanted > g.shown && g.wanted - g.shown <= port_console.tick_hz;
    g.target = g.wanted;
    g.wanted = 0;
    g.failed = g.note = NULL;
    g.last = onward ? g.shown : 0;
    g.shown = g.before = 0;
    g.landed = g.passed = g.near_target = 0;
    g.ticks = 0;
    g.began = GetTickCount64();
    scrub_pick_close();
    g.seeking = 1;
    g.from = at;
    if (!onward) {
        if (!console_scrub_ops->preview_seek(g.target)) {
            give_up("no checkpoint reaches it");
            return 0;
        }
        g.from = port_vblank_count();
    }
    come_near();
    return 1;
}

/* The game parked again. 1: the seek is over, whichever way. */
static int arrived(void)
{
    if (g.failed) give_up(g.failed);
    else if (g.landed) {
        g.seeking = 0;
        port_log("scrub: rebuilt vertical blank %u (asked for %u) from %u in %llu ms\n", g.shown, g.target, g.from,
                 GetTickCount64() - g.began);
        if (g.step_from && g.shown >= g.step_from && g.before && g.before < g.step_from) g.wanted = g.before;
        g.step_from = 0;
    } else if (++g.ticks > g.target - g.from + SPARE_BLANKS || GetTickCount64() - g.began > REPLAY_MS)
        give_up("no frame with draw ids was presented there");
    else {
        come_near();
        return 0;
    }
    return 1;
}

static void show(void)
{
    const char *shot = g.shot_open ? g.shot : NULL;
    if (g.shot_open && !shot) return; /* --scrub-at without --scrub-shot: only the replay was asked for */
    if (g.pick_vb && g.pick_vb == g.shown) {
        u32 w, h;
        scrub_pick_frame_size(&w, &h);
        scrub_pick_select((int)(g.pick_x * w), (int)(g.pick_y * h), 0, 0);
    }
    g.pick_vb = 0;
    if (shot && g.shown) scrub_pick_headless_select();
    rewind_modal(shot);
}

static void leave(void)
{
    int pause = g.paused && !rewind_resuming();
    scrub_pick_close();
    memset(&g, 0, sizeof g);
    rewind_preview_select(-1, 0);
    if (pause) rewind_repause();
}

static void finish(void)
{
    console_scrub_ops->preview_end(rewind_resuming());
    session_preview_end();
    leave();
    g_audio_preview_mute = 0;
    play_stats_capture(0);
}

int rewind_preview_work(void)
{
    if (!g.active) {
        if (!g.wanted) return 0;
        if (!begin()) { /* the Scrubber stays, with what it had */
            show();
            if (!g.wanted) leave();
            return 1;
        }
    }
    if (g.seeking && !arrived()) return 1;
    do {
        if (g.wanted && start()) return 1;
        show();
    } while (g.wanted);
    finish();
    return 1;
}
