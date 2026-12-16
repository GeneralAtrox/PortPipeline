/* Live Agent IPC's options and pipe thread (live_agent_ipc.h): \\.\pipe\pg_agent_<PID>, one client at a time.
 * Nearest existing: qa_step.c - it serves its pipe on the guest thread, which stops between steps; this pipe has a
 * thread of its own, so the game never waits on ReadFile or WriteFile. The game thread's side is live_agent_tap.c. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "live_agent_priv.h"

static HANDLE g_pipe, g_thread;
static char g_name[128];
static int g_tools, g_hotkey = 4; /* SDL_SCANCODE_A */
static char g_preset[64], g_url[256], g_model[96], g_game[96], g_script[520];
static LiveAgentReq g_req;
static char g_in[LIVE_PAYLOAD_MAX + 1];
static u8 g_out[sizeof(LiveAgentResp) + 8 + LIVE_FRAME_PIXELS * 3]; /* the reply header, then its payload */
static u8 *const g_body = g_out + sizeof(LiveAgentResp);
static u32 *g_mine, g_mine_id; /* the pipe thread's frame buffer (swapped with the newest) and its frame id */
static u64 g_capture_ms;
typedef char live_wire_sizes[sizeof(LivePad) == 12 && sizeof(LiveAgentReq) == 24 && sizeof(LiveAgentResp) == 12 ? 1 : -1];

static void copy(char *to, size_t cap, const char *from) { strncpy_s(to, cap, from ? from : "", _TRUNCATE); }

static int on(const char *v) { return v && (!strcmp(v, "on") || !strcmp(v, "1") || !strcmp(v, "true")); }

int live_agent_option(const char *arg, const char *value)
{
    static const char prefix[] = "\\\\.\\pipe\\pg_agent_";
    if (strncmp(arg, "--agent-", 8) && strcmp(arg, "--hotkey-agent-pause")) return 0;
    if (!value) return 0;
    if (!strcmp(arg, "--agent-tools")) g_tools = on(value);
    else if (!strcmp(arg, "--agent-ipc")) {
        if (strncmp(value, prefix, sizeof prefix - 1) || !value[sizeof prefix - 1]) {
            port_log_early("agents: --agent-ipc takes %s<name>, not \"%s\"\n", prefix, value);
            return 2;
        }
        copy(g_name, sizeof g_name, value);
        g_tools = 1;
    } else if (!strcmp(arg, "--agent-vlm-preset")) copy(g_preset, sizeof g_preset, value);
    else if (!strcmp(arg, "--agent-vlm-url")) copy(g_url, sizeof g_url, value);
    else if (!strcmp(arg, "--agent-vlm-model")) copy(g_model, sizeof g_model, value);
    else if (!strcmp(arg, "--agent-game")) copy(g_game, sizeof g_game, value);
    else if (!strcmp(arg, "--agent-script")) copy(g_script, sizeof g_script, value);
    else if (!strcmp(arg, "--agent-players")) live_agent_set_players(atoi(value));
    else if (!strcmp(arg, "--agent-director")) live_agent_set_director(on(value));
    else if (!strcmp(arg, "--agent-human-pause")) live_agent_set_human_pause(on(value));
    else if (!strcmp(arg, "--hotkey-agent-pause")) {
        int code = atoi(value);
        if (code > 0 && code < 512) g_hotkey = code;
    } else return 0;
    return 2;
}

int live_agent_tools(void) { return g_tools; }
int live_agent_hotkey(void) { return g_hotkey; }
const char *live_agent_pipe_name(void) { return g_name; }

const char *live_agent_setting(const char *key)
{
    if (!strcmp(key, "preset")) return g_preset[0] ? g_preset : "rtx5080-6slot";
    if (!strcmp(key, "url")) return g_url;
    if (!strcmp(key, "model")) return g_model;
    if (!strcmp(key, "game")) return g_game;
    if (!strcmp(key, "script")) return g_script;
    return "";
}

static int io(void *data, u32 size, int sending)
{
    u8 *p = data;
    while (size) {
        DWORD n = 0;
        BOOL ok = sending ? WriteFile(g_pipe, p, size, &n, NULL) : ReadFile(g_pipe, p, size, &n, NULL);
        if (!ok || !n) return 0;
        size -= n;
        p += n;
    }
    return 1;
}

/* The header and the payload already in g_body, in one write. */
static int reply(u32 len)
{
    LiveAgentResp r;
    AcquireSRWLockShared(&g_live.lock);
    r.vblank = g_live.vblank;
    r.state_flags = live_flags_locked();
    ReleaseSRWLockShared(&g_live.lock);
    r.len = len;
    memcpy(g_out, &r, sizeof r);
    return io(g_out, (u32)sizeof r + (len == 0xffffffffu ? 0u : len), 1);
}

static int refuse(void) { return reply(0xffffffffu); }

static int text(const char *s)
{
    size_t n = strlen(s);
    memcpy(g_body, s, n);
    return reply((u32)n);
}

/* Asks the game thread for something it makes at its next presented frame; waits at most 100 ms (this thread only). */
static void ask(int *want)
{
    AcquireSRWLockExclusive(&g_live.lock);
    *want = 1;
    ReleaseSRWLockExclusive(&g_live.lock);
    WaitForSingleObject(g_live.wake, 100);
}

static int get_frame(u32 seen)
{
    u32 id = 0;
    ask(&g_live.want_frame);
    u32 *got = live_swap_frame(g_mine, &id);
    if (got) g_mine = got, g_mine_id = id;
    if (!g_mine || !g_mine_id || (seen && (int)(g_mine_id - seen) <= 0)) return reply(0);
    u16 w = 320, h = 180;
    memcpy(g_body, &w, 2), memcpy(g_body + 2, &h, 2), memcpy(g_body + 4, &g_mine_id, 4);
    u8 *o = g_body + 8;
    const u8 *s = (const u8 *)g_mine;
    for (u32 i = 0; i < LIVE_FRAME_PIXELS; i++, s += 4) *o++ = s[0], *o++ = s[1], *o++ = s[2]; /* RGBA -> RGB24 */
    return reply(8u + LIVE_FRAME_PIXELS * 3u);
}

static int get_telemetry(void)
{
    ask(&g_live.want_tele);
    AcquireSRWLockShared(&g_live.lock);
    u32 n = g_live.tele_n;
    memcpy(g_body, g_live.tele, n);
    ReleaseSRWLockShared(&g_live.lock);
    if (!n) memcpy(g_body, "{}", 2), n = 2;
    return reply(n);
}

static int set_pads(u32 mask)
{
    if (g_req.len != sizeof(LivePad) * LIVE_SEATS || !mask || mask > 0xf) return refuse();
    AcquireSRWLockExclusive(&g_live.lock);
    if (g_live.state == LIVE_ACTIVE) {
        for (int s = 0; s < LIVE_SEATS; s++) {
            if (!(mask >> s & 1u)) continue;
            memcpy(&g_live.pads[s], g_in + s * sizeof(LivePad), sizeof(LivePad));
            u32 hold = g_live.pads[s].hold_vb > LIVE_LEASE_MAX ? LIVE_LEASE_MAX : g_live.pads[s].hold_vb;
            g_live.expiry[s] = g_live.vblank + hold; /* 0: let go now */
        }
    }
    ReleaseSRWLockExclusive(&g_live.lock);
    return reply(0);
}

static int capture(u32 kind)
{
    u64 now = live_now_ms();
    if (kind != 1 && kind != 2) return refuse();
    if (g_capture_ms && now - g_capture_ms < 10000) return text(""); /* the Director keeps its own 60 s */
    g_capture_ms = now;
    AcquireSRWLockExclusive(&g_live.lock);
    g_live.capture = (int)kind;
    copy(g_live.capture_reason, sizeof g_live.capture_reason, g_in);
    ReleaseSRWLockExclusive(&g_live.lock);
    return text(kind == 2 ? "queued qasnap (scene_dump where the build has no QASNAP writer)" : "queued scene_dump");
}

static int hello(int *owner)
{
    int ok = 1, peek = (g_req.arg & LIVE_HELLO_PEEK) != 0;
    if (!peek) ask(&g_live.want_tele); /* the game thread's next frame refreshes why a start is refused */
    AcquireSRWLockExclusive(&g_live.lock);
    if (!peek) {
        if (g_live.blocked || (g_live.attached && !*owner)) ok = 0;
        else {
            if (g_live.state == LIVE_STOPPED) {
                g_live.state = LIVE_ACTIVE, g_live.tripped = 0, g_live.start_ms = live_now_ms();
                live_note_locked("agents: a worker attached and started a session");
            }
            *owner = g_live.attached = 1;
            g_live.seen_ms = live_now_ms();
        }
    }
    size_t n = strlen(g_live.hello);
    memcpy(g_body, g_live.hello, n);
    ReleaseSRWLockExclusive(&g_live.lock);
    return ok ? reply((u32)n) : refuse();
}

static int dispatch(int *owner)
{
    const char *v = g_req.verb;
    if (*owner) {
        AcquireSRWLockExclusive(&g_live.lock);
        g_live.seen_ms = live_now_ms();
        ReleaseSRWLockExclusive(&g_live.lock);
    }
    if (!strcmp(v, "hello")) return hello(owner);
    if (!strcmp(v, "get_frame")) return get_frame(g_req.arg);
    if (!strcmp(v, "get_telemetry")) return get_telemetry();
    if (!strcmp(v, "capture")) return capture(g_req.arg);
    if (!*owner) return refuse(); /* a peek reads; only the session's worker drives */
    if (!strcmp(v, "ping")) {
        AcquireSRWLockExclusive(&g_live.lock);
        copy(g_live.detail, sizeof g_live.detail, g_in);
        ReleaseSRWLockExclusive(&g_live.lock);
        return reply(0);
    }
    if (!strcmp(v, "set_pads")) return set_pads(g_req.arg);
    if (!strcmp(v, "detach")) {
        AcquireSRWLockExclusive(&g_live.lock);
        live_release_locked("the agent worker detached");
        ReleaseSRWLockExclusive(&g_live.lock);
        return reply(0);
    }
    return refuse();
}

static DWORD WINAPI pipe_main(LPVOID unused)
{
    (void)unused;
    for (;;) {
        if (!ConnectNamedPipe(g_pipe, NULL) && GetLastError() != ERROR_PIPE_CONNECTED) {
            Sleep(50);
            continue;
        }
        int owner = 0;
        while (io(&g_req, sizeof g_req, 0)) {
            if (!memchr(g_req.verb, 0, sizeof g_req.verb) || g_req.len > LIVE_PAYLOAD_MAX) break;
            if (g_req.len && !io(g_in, g_req.len, 0)) break;
            g_in[g_req.len] = 0;
            if (!dispatch(&owner)) break;
        }
        AcquireSRWLockExclusive(&g_live.lock);
        if (owner) {
            g_live.attached = 0;
            if (g_live.state != LIVE_STOPPED) live_release_locked("the agent worker's pipe closed");
        }
        ReleaseSRWLockExclusive(&g_live.lock);
        DisconnectNamedPipe(g_pipe);
    }
}

int live_pipe_open(void)
{
    if (g_thread) return 1;
    if (!g_name[0]) sprintf_s(g_name, sizeof g_name, "\\\\.\\pipe\\pg_agent_%lu", GetCurrentProcessId());
    g_pipe = CreateNamedPipeA(g_name, PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                              PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, sizeof g_out, 8192, 0, NULL);
    if (g_pipe == INVALID_HANDLE_VALUE) {
        g_pipe = NULL;
        live_log("agents: cannot make the pipe %s (error %lu)", g_name, GetLastError());
        return 0;
    }
    g_live.wake = CreateEventA(NULL, FALSE, FALSE, NULL);
    g_thread = CreateThread(NULL, 0, pipe_main, NULL, 0, NULL);
    if (!g_thread) {
        CloseHandle(g_pipe);
        g_pipe = NULL;
        return 0;
    }
    SetThreadPriority(g_thread, THREAD_PRIORITY_BELOW_NORMAL);
    live_log("agents: listening on %s", g_name);
    return 1;
}
