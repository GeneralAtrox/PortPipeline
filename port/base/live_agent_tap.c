/* Live Agent IPC's game-thread side and its control (live_agent_ipc.h): the virtual seats laid over the pads, the
 * zero-stall frame and telemetry tap, and the fail-safes. Nothing here waits: the pipe is live_agent_ipc.c's thread.
 * Nearest existing: qa_step.c's qa_step_pads - it gives a frozen step's pads; these are leased and run out alone. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "live_agent_priv.h"
#include "console.h"
#include "frame_diag.h"
#include "game_log.h"
#include "host.h"
#include "rewind.h"
#include "scene_dump.h"
#include "scene_json.h"
#include "session.h"

int port_pads_max(void); /* input.c */
LiveBox g_live = {SRWLOCK_INIT, LIVE_STOPPED, 0, 0, 1, 1};
static u32 *g_back, g_published, g_hash, g_changed_vb, g_tele_vb;
static u64 g_tele_ms;
static int g_boot;

u64 live_now_ms(void) { return GetTickCount64(); }

void live_log(const char *fmt, ...)
{
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    port_log("%s\n", line);
    game_log_line("%s", line);
}

void live_note_locked(const char *line) { strncpy_s(g_live.note, sizeof g_live.note, line, _TRUNCATE); }

void live_release_locked(const char *why)
{
    if (g_live.state == LIVE_STOPPED) return;
    g_live.state = LIVE_STOPPED, g_live.tripped = 0, g_live.reap = 1, g_live.detail[0] = 0;
    memset(g_live.pads, 0, sizeof g_live.pads);
    memset(g_live.expiry, 0, sizeof g_live.expiry);
    char line[160];
    sprintf_s(line, sizeof line, "agents: session stopped (%s): every virtual seat let go", why);
    live_note_locked(line);
}

static int seats(void)
{
    int cap = port_pads_max(), n = g_live.players ? g_live.players : LIVE_SEATS;
    if (cap > LIVE_SEATS) cap = LIVE_SEATS;
    return n > cap ? cap : n < 1 ? 1 : n;
}

u32 live_flags_locked(void)
{
    u32 f = (u32)seats() << LIVE_F_PLAYERS_SHIFT;
    if (g_live.state == LIVE_ACTIVE) f |= LIVE_F_ACTIVE;
    if (g_live.state == LIVE_PAUSED) f |= LIVE_F_PAUSED;
    if (g_live.director) f |= LIVE_F_DIRECTOR;
    if (g_live.human_pause) f |= LIVE_F_HUMAN_PAUSE;
    if (g_live.tripped) f |= LIVE_F_HUMAN_TRIPPED;
    if (g_live.coop_open) f |= LIVE_F_COOP_JOIN_OPEN;
    return f;
}

#define LOCKED(...) do { AcquireSRWLockExclusive(&g_live.lock); __VA_ARGS__; ReleaseSRWLockExclusive(&g_live.lock); } while (0)

int live_agent_state(void) { int s; LOCKED(s = g_live.state); return s; }
u32 live_agent_flags(void) { u32 f; LOCKED(f = live_flags_locked()); return f; }
int live_agent_players(void) { int n; LOCKED(n = seats()); return n; }
int live_agent_attached(void) { int a; LOCKED(a = g_live.attached); return a; }
const char *live_agent_blocked(void)
{
    if (host_online_locked()) return "an online match is on";
    return session_replaying() ? "a replay is running" : NULL;
}
void live_agent_set_players(int n) { if (n >= 1 && n <= LIVE_SEATS) LOCKED(g_live.players = n); }
void live_agent_set_director(int on) { LOCKED(g_live.director = on != 0); }
void live_agent_set_human_pause(int on) { LOCKED(g_live.human_pause = on != 0); }
void live_agent_stop(const char *why) { LOCKED(live_release_locked(why ? why : "stopped")); }
int live_agent_take_reap(void) { int r; LOCKED(r = g_live.reap; g_live.reap = 0); return r; }

int live_agent_status(char *out, unsigned cap)
{
    LOCKED(strncpy_s(out, cap, g_live.detail, _TRUNCATE));
    return (int)strlen(out);
}

static void make_hello(void)
{
    char data[400], log[400];
    sprintf_s(data, sizeof data, "%s", host_data_folder());
    sprintf_s(log, sizeof log, "%s", port_log_path());
    for (char *p = data; *p; p++) if (*p == '\\') *p = '/';
    for (char *p = log; *p; p++) if (*p == '\\') *p = '/';
    const char *game = live_agent_setting("game");
    LOCKED(sprintf_s(g_live.hello, sizeof g_live.hello,
                     "{\"game\":\"%s\",\"console\":\"%s\",\"pid\":%lu,\"max_pads\":%d,\"tick_hz\":%u,"
                     "\"data_dir\":\"%s\",\"log_path\":\"%s\",\"proto\":1}",
                     game[0] ? game : port_console.id, port_console.id, GetCurrentProcessId(), port_pads_max(),
                     port_console.tick_hz ? port_console.tick_hz : 60u, data, log));
}

int live_agent_start(void)
{
    const char *why = live_agent_blocked();
    if (why) {
        live_log("agents: a session cannot start: %s", why);
        return 0;
    }
    make_hello();
    if (!live_pipe_open()) return 0;
    LOCKED(if (g_live.state == LIVE_STOPPED) g_live.state = LIVE_ACTIVE, g_live.tripped = 0, g_live.reap = 0, g_live.armed = 0,
           g_live.resume_vb = port_vblank_count(), g_live.start_ms = g_live.seen_ms = live_now_ms());
    live_log("agents: session started (%d players%s)", live_agent_players(), g_live.director ? " + Director" : "");
    return 1;
}

void live_agent_pause(int human)
{
    int done = 0;
    LOCKED(if (g_live.state == LIVE_ACTIVE) g_live.state = LIVE_PAUSED, g_live.tripped = human != 0, done = 1);
    if (done && !human) live_log("agents: paused");
}

void live_agent_resume(void)
{
    int done = 0;
    LOCKED(if (g_live.state == LIVE_PAUSED) {
        g_live.state = LIVE_ACTIVE, g_live.tripped = 0, g_live.armed = 0, done = 1;
        g_live.resume_vb = g_live.vblank;
        memset(g_live.expiry, 0, sizeof g_live.expiry); /* nothing held from before the pause comes back */
    });
    if (done) live_log("agents: resumed");
}

static int moved(const HostPad *p, const s8 *right)
{
    return p->buttons || p->l || p->r || p->x || p->y || right[0] || right[1];
}

/* Players 1..N's virtual pads, over what the devices gave; returns the seats kept connected. STOPPED: one branch. */
u32 live_agent_pads(HostPad *pad, u32 n, s8 right[][2], int human)
{
    if (!g_live.state) return 0;
    LivePad v[LIVE_SEATS];
    u32 exp[LIVE_SEATS], vb = port_vblank_count(), mask = 0;
    int st, hp, count, tripped = 0;
    AcquireSRWLockExclusive(&g_live.lock);
    g_live.vblank = vb;
    if (g_live.state == LIVE_ACTIVE && !human && vb - g_live.resume_vb >= LIVE_RESUME_QUIET_VB) g_live.armed = 1;
    if (g_live.state == LIVE_ACTIVE && human && g_live.human_pause && g_live.armed)
        g_live.state = LIVE_PAUSED, g_live.tripped = tripped = 1; /* this tick: the human's press passes, ours is gone */
    st = g_live.state, hp = g_live.human_pause, count = seats();
    memcpy(v, g_live.pads, sizeof v);
    memcpy(exp, g_live.expiry, sizeof exp);
    ReleaseSRWLockExclusive(&g_live.lock);
    if (tripped) game_log_line("agents: paused by the human's input");
    for (u32 s = 0; s < (u32)count && s < n; s++) {
        mask |= 1u << s; /* paused seats stay connected at neutral: no "controller unplugged" */
        if (st != LIVE_ACTIVE || (int)(vb - exp[s]) >= 0) continue;
        if (!hp && moved(&pad[s], right[s])) continue; /* co-pilot: the human's seat input wins while held */
        pad[s].buttons = v[s].buttons, pad[s].l = v[s].lt, pad[s].r = v[s].rt, pad[s].x = v[s].lx, pad[s].y = v[s].ly;
        right[s][0] = v[s].rx, right[s][1] = v[s].ry;
    }
    return mask;
}

/* Pipe thread: the newest frame for the buffer it hands back, or NULL when none is newer. */
u32 *live_swap_frame(u32 *mine, u32 *id)
{
    u32 *got = NULL;
    AcquireSRWLockExclusive(&g_live.lock);
    if (g_live.frame_fresh) got = g_live.frame_front, g_live.frame_front = mine, g_live.frame_fresh = 0, *id = g_live.frame_id;
    ReleaseSRWLockExclusive(&g_live.lock);
    return got;
}

static void publish_frame(void)
{
    const u32 *rgba = NULL;
    const FrameInfo *info = frame_recent(&rgba);
    if (!info || !rgba || info->vb == g_published) return;
    if (!g_back && !(g_back = malloc(LIVE_FRAME_PIXELS * sizeof *g_back))) return;
    memcpy(g_back, rgba, LIVE_FRAME_PIXELS * sizeof *g_back);
    g_published = info->vb;
    u32 *old;
    LOCKED(old = g_live.frame_front; g_live.frame_front = g_back; g_live.frame_id = info->vb ? info->vb : 1;
           g_live.frame_fresh = 1; g_live.want_frame = 0);
    g_back = old;
    SetEvent(g_live.wake);
}

static void telemetry(u32 flags)
{
    Json j = {0};
    const u32 *rgba = NULL;
    const FrameInfo *info = frame_recent(&rgba);
    u32 vb = port_vblank_count(), hash = 2166136261u;
    u64 now = live_now_ms();
    for (u32 i = 0; rgba && i < LIVE_FRAME_PIXELS; i += 97) hash = (hash ^ rgba[i]) * 16777619u;
    if (hash != g_hash) g_hash = hash, g_changed_vb = vb;
    double hz = g_tele_ms && now > g_tele_ms ? (vb - g_tele_vb) * 1000.0 / (double)(now - g_tele_ms) : 0.0;
    g_tele_vb = vb, g_tele_ms = now;
    json_f(&j, "{\"vblank\":%u,\"fps\":%.1f,\"game_hz\":%.1f,\"coop_join\":%d,\"state_flags\":%u,\"fields\":{", vb,
           info ? info->play.fps : 0.0, hz, port_coop_join_showing(), flags);
    for (u32 i = 0; i < scene_field_count; i++) {
        json_f(&j, "%s\"%s\":", i ? "," : "", scene_fields[i].key);
        scene_field_value(&j, &scene_fields[i], 0);
    }
    json_put(&j, "},\"counts\":{");
    for (u32 c = 0; c < scene_count_count; c++) {
        int k = 0;
        for (u32 i = 0; i < scene_counts[c].of_count; i++) {
            const SceneField *f = scene_field(scene_counts[c].of[i]);
            const u8 *b = f ? scene_field_bytes(f) : NULL;
            for (u32 x = 0; b && x < f->size; x++) if (b[x]) { k++; break; }
        }
        json_f(&j, "%s\"%s\":%d", c ? "," : "", scene_counts[c].key, k);
    }
    json_f(&j, "},\"health\":{\"audio_gaps\":%llu,\"freeze_vb\":%u}}", info ? (unsigned long long)info->sound.gaps : 0ull,
           vb - g_changed_vb);
    if (j.p && j.n > LIVE_TELE_MAX) { /* too many fields for one reply: the rest still serves the Director */
        j.n = 0;
        json_f(&j, "{\"vblank\":%u,\"fps\":%.1f,\"game_hz\":%.1f,\"state_flags\":%u,\"fields\":{},\"counts\":{},"
                   "\"health\":{\"freeze_vb\":%u}}", vb, info ? info->play.fps : 0.0, hz, flags, vb - g_changed_vb);
    }
    if (j.p) LOCKED(memcpy(g_live.tele, j.p, j.n); g_live.tele_n = j.n; g_live.want_tele = 0);
    free(j.p);
    SetEvent(g_live.wake);
}

/* Each presented frame. Detached or stopped: two loads and a branch. */
void live_agent_poll(u32 frame)
{
    (void)frame;
    if (!g_boot) { /* --agent-ipc: the pipe waits for a manual attach from the first frame */
        g_boot = 1;
        if (live_agent_pipe_name()[0]) make_hello(), live_pipe_open();
    }
    if (!g_live.state && !g_live.note[0] && !g_live.attached && !g_live.want_tele && !g_live.want_frame &&
        !g_live.capture) return;
    const char *blocked = live_agent_blocked();
    u64 now = live_now_ms();
    char note[160] = "", reason[121];
    int want_frame, want_tele, capture;
    u32 flags;
    AcquireSRWLockExclusive(&g_live.lock);
    g_live.blocked = blocked;
    g_live.vblank = port_vblank_count();
    g_live.coop_open = port_coop_join_showing();
    if (g_live.state != LIVE_STOPPED) {
        if (blocked) live_release_locked(blocked);
        else if (g_live.attached && now - g_live.seen_ms > LIVE_HEARTBEAT_MS) live_release_locked("no heartbeat for 1.5 s");
        else if (!g_live.attached && now - g_live.start_ms > LIVE_CONNECT_MS) live_release_locked("no worker connected in 20 s");
    }
    if (g_live.note[0]) strcpy_s(note, sizeof note, g_live.note), g_live.note[0] = 0;
    want_frame = g_live.want_frame, want_tele = g_live.want_tele, capture = g_live.capture, g_live.capture = 0;
    strcpy_s(reason, sizeof reason, g_live.capture_reason);
    flags = live_flags_locked();
    ReleaseSRWLockExclusive(&g_live.lock);
    if (note[0]) live_log("%s", note);
    if (want_frame) publish_frame();
    if (want_tele) telemetry(flags);
    if (capture) {
        game_log_line("agents: capture %s (%s)", capture == 2 ? "qasnap, as a scene dump" : "scene_dump", reason);
        scene_dump_request(); /* a QASNAP01 writer is per console (dc_qa_snapshot.c): the shared dump stands in */
    }
}
