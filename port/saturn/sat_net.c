/* One v2 tick per VBlank. sat_net_step.c owns guest re-entry during corrections. */
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#define SAT_NET_INTERNAL
#include "sat.h"
#include "sat_sys.h"
#include "sat_game.h"
#include "sat_net.h"
#include "game_log.h"
#include "host.h"
#include "netplay_ui.h"
#include "np_match.h"
#include "np_lobby.h"

SatNet sat_net;
#define S sat_net
enum { BINS = 2000 };
static u8 g_present;
static u16 g_words[SAT_MAX_SEATS]; /* authoritative, active high, two bytes per player */
static LARGE_INTEGER g_freq;
static LONGLONG g_last; /* when the last vertical blank went */
static u32 g_bins[BINS + 1], g_frames, g_hashes;
static double g_cost_max, g_hash_ms, g_hash_max;

int sat_net_on(void) { return S.on || sat_net_remote(); }
long long sat_net_next(void) { return g_freq.QuadPart ? g_last + g_freq.QuadPart / sat_sys_hz() : 0; }
u32 sat_net_get32(const u8 *p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
void sat_net_put32(u8 *p, u32 v) { p[0] = (u8)v, p[1] = (u8)(v >> 8), p[2] = (u8)(v >> 16), p[3] = (u8)(v >> 24); }
static LONGLONG now(void)
{
    LARGE_INTEGER c;
    if (!g_freq.QuadPart) QueryPerformanceFrequency(&g_freq);
    QueryPerformanceCounter(&c);
    return c.QuadPart;
}
static double ms(LONGLONG t) { return (double)t * 1000.0 / (double)g_freq.QuadPart; }

/* ---- the adapter (base/netplay.h NpGame) ---- */
/* FNV-1a in 32-bit lanes (the kit is a 32-bit build, where a 64-bit multiply is a call): eight chains side by side */
static u64 ram_hash(void *ctx, u32 f)
{
    LONGLONG t = now();
    u32 l[8] = {0x811c9dc5u, 0x050c5d1fu, 0x9e3779b9u, 0x7f4a7c15u, 0x85ebca6bu, 0xc2b2ae35u, 0x27d4eb2fu, 0x165667b1u};
    const u32 *a = (const u32 *)sat_ram_h(), *b = (const u32 *)sat_ram_l();
    u64 h = 0;
    (void)ctx;
    if (S.test_frame && f >= (u32)S.test_frame && f == S.tick) sat_net_plant(f), S.test_frame = 0;
    for (u32 k = 0; k < SAT_WRAM_SIZE / 4u; k += 4)
        for (u32 j = 0; j < 4; j++) l[j] = (l[j] ^ a[k + j]) * 16777619u, l[j + 4] = (l[j + 4] ^ b[k + j]) * 16777619u;
    for (u32 j = 0; j < 8; j++) h = (h ^ l[j]) * 0x100000001b3ull;
    if (SAT_G(addon_hash)) h = SAT_G(addon_hash)(h);
    g_hashes++, g_hash_ms += ms(now() - t);
    if (ms(now() - t) > g_hash_max) g_hash_max = ms(now() - t);
    return h;
}

/* a frame waits for the other copy: the window, then an in-between frame that is due or a slice of the wait */
static void idle(void *ctx, NpWaitFor what, u32 waited_ms)
{
    (void)ctx;
    if (what == NP_WAIT_FIRST && waited_ms > 60000) sat_game_lobby_back("no-player"); /* a match the game's own menu started */
    sat_net_idle(0);
}

static void event(void *ctx, const NpEvent *e)
{
    (void)ctx;
    if (e->kind == NP_EV_TURNED_AWAY && !e->said) sat_online_refused(); /* another version (said: a full room) */
}

static void log_line(void *ctx, const char *line)
{
    (void)ctx;
    if (!strncmp(line, "network:", 8)) port_log("%s\n", line);
    else game_log_line("%s", line);
}

void sat_net_game(NpGame *g)
{
    memset(g, 0, sizeof *g);
    g->players = sat_net_players(), g->input_size = 2, g->tick_word = "frame";
    sat_net_rollback(&g->rollback);
    g->hash = ram_hash, g->idle = idle, g->event = event, g->log = log_line;
}

/* ---- the frame loop ---- */
static void stop(const char *note, const char *why, int code)
{
    sat_game_lobby_back(note); /* a match the game's own menu started goes back to it */
    port_exit(why, code);
    for (;;) pace_wait_us(1000000); /* another thread is ending the run */
}

void sat_net_frame(void)
{
    HostPad pad[HOST_PADS];
    NpTick t;
    u32 f = S.tick, bin;
    u16 w;
    u8 in[2];
    LONGLONG t0;
    u64 w0;
    double cost;
    if (!S.on) return;
    if (S.host && S.pace) sat_net_pace();
    t0 = now(), w0 = np_waited_us(S.s);
    host_pads_read(pad);
    w = (u16)sat_pad_word(&pad[S.controller]);
    if (!S.live) sat_online_watch(f, w);
    if (!S.host && autoload_fn) w = 0; /* the auto-load drives player 1's pad only */
    in[0] = (u8)w, in[1] = (u8)(w >> 8);
    if (np_tick(S.s, f, in, &t) != NP_GO) {
        NpEnd e = np_end(S.s);
        if (S.live) { sat_net_poll(); return; }
        if (e == NP_END_STATE) stop("state", np_diagnostic(S.s), PORT_EXIT_NET_FAILED);
        if (e == NP_END_DESYNC) stop("out-of-step", "netplay: the two copies went out of step", PORT_EXIT_NET_DESYNC);
        if (e == NP_END_HOST_LEFT) {
            np_finish(S.s, 2000);
            stop("they-left", "netplay: the host left the game", PORT_EXIT_OK);
        }
        stop("link-lost", "netplay: the host left", PORT_EXIT_OK);
    }
    sat_net_record(&t);
    S.tick++;
    if (!S.live && S.stop && sat_vblank_count() + 1 == S.stop &&
        np_barrier(S.s, f, ram_hash(NULL, f), 10000) != NP_GO)
        stop("state", "netplay: final barrier failed", PORT_EXIT_NET_DESYNC);
    cost = ms(now() - t0) - (double)(np_waited_us(S.s) - w0) / 1000.0;
    if (cost < 0) cost = 0;
    bin = (u32)(cost * 100.0);
    g_bins[bin < BINS ? bin : BINS]++, g_frames++;
    if (cost > g_cost_max) g_cost_max = cost;
    g_last = now(); /* the blank goes now */
}

/* Also fits PortAddonNetOps.host_tick. Publish all seats atomically on
 * the game thread. Only the two physical ports go through the SMPC. */
void sat_net_accept_tick(void *ctx, uint32_t tick, const NpTick *t)
{
    (void)ctx;
    (void)tick;
    g_present = (u8)(t->present & 0xffu);
    for (unsigned p = 0; p < SAT_MAX_SEATS; p++) {
        const u8 *record = t->input + 2 * p;
        g_words[p] = (g_present >> p) & 1u ? (u16)(record[0] | record[1] << 8) : 0;
    }
}

u32 sat_net_pads_n(u32 *data, unsigned max_seats)
{
    unsigned n = max_seats < SAT_MAX_SEATS ? max_seats : SAT_MAX_SEATS;
    for (unsigned p = 0; p < n; p++) data[p] = (~(u32)g_words[p] & 0xffffu) | 0x0700u;
    return 1u | g_present;
}

/* the four-element form: callers on the stack hold u32[4] (Bomberman, Blast Chamber, the SMPC) */
u32 sat_net_pads(u32 data[4]) { return sat_net_pads_n(data, 4); }

static double pct(double p)
{
    u32 want = (u32)(p * g_frames), sum = 0;
    for (u32 b = 0; b <= BINS; b++)
        if ((sum += g_bins[b]) > want) return b == BINS ? g_cost_max : (b + 1) * 0.01;
    return g_cost_max;
}

void sat_net_end(void)
{
    static int done;
    NpSummary m;
    if (done) return;
    np_match_unlist(), np_lobby_flush(1500); /* a title's own room leaves the public list (sat_room.c) */
    if (!S.s) { np_live_register(NULL, NULL); return; }
    done = 1;
    np_summary(S.s, &m);
    NpTelemetry stats;
    np_telemetry(S.s, &stats);
    port_log("netplay: final tick %u vb %u mask %x RAM %016llx peers %u rollbacks %u resyncs %u checks %u end %d\n",
             S.tick - 1, sat_vblank_count(), g_present, ram_hash(NULL, S.tick), stats.peers, stats.rollbacks,
             stats.resyncs, m.checks_matched, np_end(S.s));

    game_log_line("netplay: end at frame %u as the %s: %u checks matched, %u resyncs; waited for peers in %u frames (%.0f ms in all, longest %.0f ms)",
                  sat_vblank_count(), S.host ? "host" : "joiner", m.checks_matched, stats.resyncs,
                  m.waits, m.wait_ms, m.wait_max_ms);
    game_log_line("netplay: netplay's frame cost p50 %.2f ms, p99 %.2f ms, worst %.2f ms over %u frames; RAM hash %.2f ms on average, worst %.2f ms",
                  pct(0.5), pct(0.99), g_cost_max, g_frames, g_hashes ? g_hash_ms / g_hashes : 0.0, g_hash_max);
    game_log_line("netplay: link: round trip %u ms, %u packets sent, %u received, %u resent, %u bad; the test network dropped %u",
                  m.link.rtt_ms, m.link.sent, m.link.received, m.link.retransmits, m.link.bad, m.lost);
    if (S.live) np_live_register(NULL, NULL);
    else np_close(S.s, 2000);
    S.s = NULL;
}
