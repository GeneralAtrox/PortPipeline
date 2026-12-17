/* The guest and the session recorder travel together. File loads, unsafe
 * intervals and changes of provider invalidate the old timeline. No guest
 * memory is inspected here. The save-state kits unwind their stacks through
 * their existing save_state_poll return path. */
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "rewind.h"
#include "base.h"
#include "rewind_limits.h"
#include "save_state.h"
#include "session.h"
#include "host.h"
#include "frame_diag.h"

const ConsoleRewindOps *console_rewind_ops;

static size_t retained;
typedef struct Checkpoint {
    u32 vb;
    SessionCursor cursor;
    size_t bytes;
    void *token;
} Checkpoint;
static Checkpoint history[REWIND_LONGEST + 2];
static unsigned count;
static const ConsoleRewindOps *provider;
static volatile LONG requested, scrub, window_scrub;
static volatile LONG duration = -1, discard, room_live;
static u32 target, test_at, test_to, shot_at;
static const char *shot_path;

static void thin_history(u32 vb, u32 step);
static void make_room(u32 incoming);
#include "rewind_worker.h"

unsigned rewind_seconds(void)
{
    /* 60 seconds unless a setting or --rewind-seconds says otherwise. A --fixed-clock run (a check, a replay)
     * keeps it off, so the judge's runs are unchanged; DP_REWIND_MB still opts one in. */
    if (duration < 0) InterlockedCompareExchange(&duration, rewind_override_mb() || !host_fixed_clock() ? 60 : 0, -1);
    return (unsigned)duration;
}

int rewind_enabled(void) { return rewind_seconds() != 0; }

static int valid(unsigned s)
{
    return !s || s == 15 || s == 30 || s == 60 || s == 120 || s == 300;
}

void rewind_set_seconds(unsigned seconds)
{
    char value[12];
    if (!valid(seconds)) return;
    InterlockedExchange(&duration, (LONG)seconds);
    if (!seconds) InterlockedExchange(&discard, 1);
    sprintf_s(value, sizeof value, "%u", seconds);
    port_setting_set("rewind-seconds", value);
}

void rewind_set_enabled(int on) { rewind_set_seconds(on ? 60 : 0); }

RewindUsage rewind_usage(void)
{
    RewindUsage u = {0};
    unsigned seconds = rewind_seconds();
    if (!seconds) return u;
    if (console_rewind_ops && console_rewind_ops->usage) {
        console_rewind_ops->usage(&u, seconds);
        return u;
    }
    /* Until the first capture, allow a complete native image plus guest
     * memory. Opaque providers without counters can only be estimated. */
    history_enter();
    u.points = count;
    u.ram = retained;
    history_leave();
    u64 cost = u.points && u.ram ? u.ram / u.points :
               (u64)port_console.native_w * port_console.native_h * 4 + (4u << 20);
    if (console_rewind_ops) cost += 12u << 20;
    u64 limit = rewind_window_budget(seconds);
    u.estimated_ram = cost * rewind_points(seconds);
    if (u.estimated_ram > limit) u.estimated_ram = limit;
    return u;
}

int rewind_supported(void)
{
    if (console_rewind_ops)
        return console_rewind_ops->step_back ||
               (console_rewind_ops->capture && console_rewind_ops->restore && console_rewind_ops->release);
    return !(port_console.flags & PORT_CONSOLE_STATE_REPLAY) && save_state_offered();
}

void rewind_online_room(int on) { InterlockedExchange(&room_live, on != 0); }
int rewind_online(void) { return room_live || host_online_locked() != NULL; }

int rewind_available(int gameplay)
{
    if (session_replaying()) return 0;
    /* Live rollback rooms run the guest on a fixed clock too. */
    if (rewind_online()) return !gameplay;
    if (host_fixed_clock()) return 0;
    return !gameplay || (rewind_enabled() && rewind_supported());
}

static void release(Checkpoint *p)
{
    if (provider) provider->release(p->token);
    else save_state_free((SaveStateIn *)p->token);
    retained -= p->bytes;
    p->token = NULL;
}

static void evict(unsigned i)
{
    release(&history[i]);
    --count;
    memmove(history + i, history + i + 1, sizeof history[0] * (count - i));
}

/* Keep the left edge when provider-owned blocks or a large save put the
 * history over budget. Preserve the newest existing point if capture can
 * still fail. For a completed save the incoming point replaces it. */
static void make_room(u32 incoming)
{
    unsigned victim = 0;
    u32 best = ~0u;
    for (unsigned i = 1; i < count && (incoming || i + 1 < count); ++i) {
        u32 span = (i + 1 == count ? incoming : history[i+1].vb) - history[i-1].vb;
        if (span < best) best = span, victim = i;
    }
    evict(victim);
}

int rewind_evict_oldest(void)
{
    history_enter();
    int found = count != 0;
    if (found) make_room(0);
    history_leave();
    return found;
}

static void thin_history(u32 vb, u32 step)
{
    /* Keep the predecessor of the left edge until its successor reaches
     * that edge. Otherwise every other second starts with a dead zone. */
    u32 window = rewind_seconds() * step;
    while (count > 1 && vb - history[1].vb >= window) evict(0);
    /* Wait for the successor to reach 15 s so a fractional selection
     * inside the recent tier always has a one-second predecessor. Never
     * widen a gap caused by a missed or delayed save. */
    for (unsigned i = 1; i + 1 < count && vb - history[i+1].vb >= REWIND_RECENT_SECONDS * step; ) {
        if (history[i+1].vb - history[i-1].vb <= 2 * step) evict(i);
        else ++i;
    }
}

static void clear_gameplay(const ConsoleRewindOps *next)
{
    history_enter();
    while (count) release(&history[--count]);
    provider = next;
    history_leave();
    target = 0;
}

/* The menu can run on the window thread. Release only on the game thread,
 * even if the player switched back on before the next tick. Keep F6 intact. */
static int gameplay_disabled(void)
{
    int off = !rewind_enabled();
    if ((discard && InterlockedExchange(&discard, 0)) || (off && (latest_vb() || target || requested || provider != console_rewind_ops))) {
        worker_stop();
        clear_gameplay(console_rewind_ops);
        if (console_rewind_ops && console_rewind_ops->discard) console_rewind_ops->discard();
        InterlockedExchange(&requested, 0);
        LONG r = save_state_pending;
        if ((r & 255) == REWIND_SLOT) InterlockedCompareExchange(&save_state_pending, 0, r);
    }
    return off;
}

void rewind_reset(void)
{
    /* A device change or a persistent write can invalidate every checkpoint
     * while play continues. Neither affects already captured thumbnails. */
    clear_gameplay(console_rewind_ops);
}

void rewind_shutdown(void)
{
    InterlockedExchange(&window_scrub, 0);
    InterlockedExchange(&scrub, 0);
    InterlockedExchange(&requested, 0);
    LONG r = save_state_pending;
    if ((r & 255) == REWIND_SLOT) InterlockedCompareExchange(&save_state_pending, 0, r);
    worker_stop();
    clear_gameplay(NULL);
    if (console_rewind_ops && console_rewind_ops->discard) console_rewind_ops->discard();
    frame_diag_shutdown();
}

void rewind_scrub_on_window(void) { InterlockedExchange(&window_scrub, 1); }

/* A request for the history is answered or explained, never dropped in silence. */
static void show_history(const char *shot)
{
    if (rewind_available(0)) rewind_modal(shot);
    else port_log("scrub: not available in a replay or a fixed-clock check\n");
}

int rewind_scrub_paused(void)
{
    if (!InterlockedExchange(&scrub, 0)) return 0;
    show_history(NULL);
    return target != 0;
}

void rewind_request(int visual)
{
    InterlockedExchange(visual ? &scrub : &requested, 1);
}

void rewind_key(void)
{
    rewind_request(!rewind_available(1));
}

void rewind_pads(const HostPad *pad, u32 n)
{
    static int down;
    int held = 0;
    for (u32 i = 0; i < n && !held; i++) held = input_bind_held(INPUT_BIND_REWIND, &pad[i]);
    if (held && !down) rewind_request(!rewind_available(1));
    down = held;
}

int rewind_option(const char *arg, const char *value)
{
    if (!strcmp(arg, "--rewind-seconds")) {
        char *end = NULL;
        unsigned long s = value ? strtoul(value, &end, 10) : 0;
        if (!value || *value < '0' || *value > '9' || *end || !valid(s))
            port_log("rewind: expected 0, 15, 30, 60, 120 or 300 seconds\n");
        else InterlockedExchange(&duration, (LONG)s);
    } else if (!strcmp(arg, "--rewind-60s")) {
        if (!value || (strcmp(value, "on") && strcmp(value, "off"))) {
            port_log("rewind: expected --rewind-60s on or off\n");
            return 2;
        }
        InterlockedExchange(&duration, !strcmp(value, "on") ? 60 : 0);
    } else if (!strcmp(arg, "--rewind-test")) {
        if (sscanf_s(value, "%u->%u", &test_at, &test_to) < 1) return 0;
        if (!rewind_enabled()) InterlockedExchange(&duration, 60);
    } else if (!strcmp(arg, "--scrub-at")) shot_at = (u32)strtoul(value, NULL, 10);
    else if (!strcmp(arg, "--scrub-shot")) shot_path = value;
    else return 0;
    return 2;
}

u32 rewind_checkpoint(u32 vb)
{
    if (!rewind_available(1) || discard) return 0;
    if (console_rewind_ops && console_rewind_ops->step_back) {
        u32 found = console_rewind_ops->seek ? console_rewind_ops->seek(vb, 0) : 0;
        return found <= vb ? found : 0;
    }
    history_enter();
    unsigned i = provider == console_rewind_ops ? count : 0;
    while (i && history[i-1].vb > vb) --i;
    u32 found = i ? history[i-1].vb : 0;
    history_leave();
    return found;
}

void rewind_resume(u32 vb) { target = rewind_checkpoint(vb); }

static int safe(void)
{
    return rewind_available(1) && (!provider || !provider->safe || provider->safe());
}

int rewind_safe_point(int load)
{
    if (gameplay_disabled()) return 0;
    u32 vb = port_vblank_count();
    if (provider != console_rewind_ops || !safe() || (provider && provider->step_back)) {
        rewind_reset();
        return 0;
    }
    if (load) {
        worker_drain();
        u32 wanted = target;
        target = 0;
        for (unsigned i = count; i; i--) {
            Checkpoint *p = &history[i-1];
            if (p->vb != wanted) continue;
            if (!(provider ? provider->restore(p->token) : save_state_apply((const SaveStateIn *)p->token))) break;
            session_truncate(&p->cursor);
            history_enter();
            while (count > i) release(&history[--count]);
            history_leave();
            frame_diag_truncate(p->vb);
            port_log("rewind: restored %u -> %u, pad reads %u\n", vb, p->vb, p->cursor.reads);
            return 1;
        }
        host_notice("Could not restore this checkpoint");
        return 0;
    }
    if (!provider) worker_submit(vb);
    else {
        Checkpoint p = {vb};
        p.token = provider->capture(vb);
        if (p.token) {
            session_cursor(&p.cursor);
            history_enter();
            commit_point(p);
            history_leave();
        }
    }
    return 0;
}

void rewind_tick(u32 vb)
{
    if (gameplay_disabled()) return;
    u32 step = port_console.tick_hz ? port_console.tick_hz : 60u;
    u32 latest = latest_vb();
    if (provider != console_rewind_ops || vb < latest) rewind_reset(), latest = 0;
    if (!safe()) {
        if (latest || target) rewind_reset();
        InterlockedExchange(&requested, 0);
        return;
    }
    if (provider && !target) {
        history_enter();
        thin_history(vb, step);
        history_leave();
    }
    if (provider && provider->step_back) {
        if (InterlockedExchange(&requested, 0) || target) {
            u32 wanted = target;
            target = 0;
            if (wanted ? !provider->seek(wanted, 1) : !provider->step_back(5)) host_notice("No rewind checkpoint available");
        }
        return;
    }
    if (InterlockedExchange(&requested, 0) || (test_at && vb >= test_at)) {
        u32 to = vb > 5 * step ? vb - 5 * step : 0;
        if (test_at && vb >= test_at) {
            if (test_to) to = test_to;
            test_at = 0;
        }
        rewind_resume(to);
        history_enter();
        if (!target && count) target = history[0].vb;
        history_leave();
        if (!target) host_notice("No rewind history yet");
    }
    if (!target && (!vb || vb % step || latest == vb || worker_busy())) return;
    if (provider) {
        rewind_safe_point(target != 0);
    } else {
        LONG r = (target ? SAVE_STATE_LOAD : SAVE_STATE_SAVE) << 8 | REWIND_SLOT;
        /* Saturn can wait many blanks for a safe capture. A load can run
         * sooner, so let it replace our own capture, never a manual save. */
        if (InterlockedCompareExchange(&save_state_pending, r, 0) && target)
            InterlockedCompareExchange(&save_state_pending, r, SAVE_STATE_SAVE << 8 | REWIND_SLOT);
    }
}

void rewind_frame(void)
{
    int test = shot_at && port_vblank_count() >= shot_at;
    if (test) {
        shot_at = 0;
        history_enter();
        unsigned points = count;
        size_t bytes = retained;
        history_leave();
        port_log("scrub: ring=%zu bytes, base checkpoints=%u payload=%zu bytes, budget=%zu bytes\n",
                 frame_history_bytes(), points, bytes, rewind_window_budget(rewind_seconds()));
    }
    if ((!window_scrub && InterlockedExchange(&scrub, 0)) || test) show_history(test ? shot_path : NULL);
    if (console_rewind_ops) rewind_tick(port_vblank_count());
    else if (!rewind_available(1)) InterlockedExchange(&requested, 0);
}
