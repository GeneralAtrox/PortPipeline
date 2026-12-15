/* Room setup. Initialise the registry and state provider before np_start.
 * Both launch options and the live overlay use the same adapter. */
#include <windows.h>
#include <bcrypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define SAT_NET_INTERNAL
#include "sat.h"
#include "sat_sys.h"
#include "sat_cd.h"
#include "sat_part.h"
#include "sat_game.h"
#include "sat_net.h"
/* A game can override the shared room defaults in game.json. */
#ifndef SAT_NETPLAY
#define SAT_NETPLAY 1
#define SAT_NET_PORT 29720
#define SAT_NET_DELAY 3
#define SAT_NET_HASH_EVERY 60
#define SAT_NET_TEST_BYTE 0x060fffffu
#endif

#include "console.h"
#include "game_log.h"
#include "session.h"
#include "host.h"

static struct {
    const char *host, *join;
    int port, delay, wait, every, pace, loss, lag, jitter, test_frame;
    u32 test_addr;
    int seats;
} g_opt = {.delay = -1, .every = -1, .pace = 1};

int sat_net_option(const char *a, const char *v)
{
    if (strncmp(a, "--net", 5) || (a[5] && a[5] != '-') || !v) return 0;
    if (!strcmp(a, "--net")) return 2; /* ignore the old restart menu's saved address */
    if (!strcmp(a, "--net-host")) g_opt.host = strcmp(v, "off") && *v ? v : NULL, g_opt.join = NULL;
    else if (!strcmp(a, "--net-join")) g_opt.join = strcmp(v, "off") && *v ? v : NULL, g_opt.host = NULL;
    else if (!strcmp(a, "--net-players")) g_opt.seats = atoi(v);
    else if (!strcmp(a, "--net-menu")) sat_lobby_match = strcmp(v, "off") != 0;
    else if (!strcmp(a, "--net-port")) g_opt.port = atoi(v);
    else if (!strcmp(a, "--net-delay")) g_opt.delay = atoi(v);
    else if (!strcmp(a, "--net-wait")) g_opt.wait = strcmp(v, "off") != 0;
    else if (!strcmp(a, "--net-hash-every")) g_opt.every = atoi(v);
    else if (!strcmp(a, "--net-pace")) g_opt.pace = strcmp(v, "off") != 0;
    else if (!strcmp(a, "--net-test-loss")) g_opt.loss = atoi(v);
    else if (!strcmp(a, "--net-test-lag")) g_opt.lag = atoi(v);
    else if (!strcmp(a, "--net-test-jitter")) g_opt.jitter = atoi(v);
    else if (!strcmp(a, "--net-test-desync")) {
        char *e;
        g_opt.test_frame = (int)strtoul(v, &e, 10);
        if (*e == ',') g_opt.test_addr = (u32)strtoul(e + 1, NULL, 16);
    } else return 0;
    return 2;
}

#include "netplay_ui.h"
#include "np_discover.h"
#include "save_state.h"
#include "port_addon.h"
#include "np_match.h"
#define S sat_net
static LONGLONG g_deadline;
static NpConfig config;
static NpGame game;
static int old_fast, old_det;
static u8 code_hash[NET_DIGEST];
void sat_net_plant(u32 f) /* --net-test-desync: this side only */
{
    u32 a = S.test_addr, o = a & (SAT_WRAM_SIZE - 1u);
    u8 *p = (a & 0x0ff00000u) == SAT_WRAM_H_BASE ? sat_ram_h() + o : (a & 0x0ff00000u) == SAT_WRAM_L_BASE ? sat_ram_l() + o : NULL;
    if (!p) {
        game_log_line("netplay: TEST: %08x is not in work RAM; nothing flipped", a);
        return;
    }
    *p ^= 0x10u;
    game_log_line("netplay: TEST: this copy flipped a bit of %08x at frame %u (a planted desync)", a, f);
}

void sat_net_pace(void) /* the host: the game's own rate on the real clock (the --det timeline has none) */
{
    LARGE_INTEGER c, fq;
    LONGLONG t, per;
    QueryPerformanceCounter(&c), QueryPerformanceFrequency(&fq);
    t = c.QuadPart, per = fq.QuadPart / (LONGLONG)SAT_FRAME_HZ;
    if (!g_deadline || t > g_deadline + 6 * per) g_deadline = t; /* far behind: start again from now */
    sat_net_idle(g_deadline);
    g_deadline += per;
}

/* Online play waits on the --det timeline, outside sat_spin, so the in-between frames (sat_inb.c) that come due are drawn
 * here as sat_spin's wait does on the real clock: until `until` (the host's pace), or with until 0 one slice of a wait for
 * the other copy (the window's events, then up to 2 ms or until a frame is due, and that frame). The waiting is not the
 * game's work (sat_perf.c); a frame drawn keeps its own time. */
void sat_net_idle(LONGLONG until)
{
    LARGE_INTEGER c, fq;
    LONGLONG due;
    QueryPerformanceFrequency(&fq);
    if (!until) {
        u32 wait = 2;
        sat_perf_wait_begin();
        if (!sat_video_headless()) gfx_pump();
        QueryPerformanceCounter(&c);
        if ((due = sat_inb_due()) != 0) wait = c.QuadPart >= due ? 0u : (u32)((due - c.QuadPart) * 1000 / fq.QuadPart);
        if (wait) np_wait(S.s, wait < 2u ? wait : 2u);
        sat_perf_wait_end();
        QueryPerformanceCounter(&c);
        sat_inb_poll(c.QuadPart, sat_net_next());
        return;
    }
    for (;;) {
        LONGLONG to = until;
        QueryPerformanceCounter(&c);
        if ((due = sat_inb_due()) != 0 && c.QuadPart >= due) { /* drawn, or skipped when there is no time: either moves on */
            sat_inb_poll(c.QuadPart, until);
            continue;
        }
        if (c.QuadPart >= until) return;
        if (due && due < to) to = due;
        sat_perf_wait_begin();
        pace_wait_us((u64)((to - c.QuadPart) * 1000000 / fq.QuadPart));
        sat_perf_wait_end();
    }
}

static int digest(const u8 *image, u32 size, u8 out[NET_DIGEST])
{
    static const char tag[] = "saturn netplay 2";
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE h = NULL;
    int ok = 0;
    memset(out, 0, NET_DIGEST);
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0))) return 0;
    if (BCRYPT_SUCCESS(BCryptCreateHash(alg, &h, NULL, 0, NULL, 0, 0))) {
        BCryptHashData(h, (PUCHAR)tag, sizeof tag, 0);
        if (port_console.version) BCryptHashData(h, (PUCHAR)port_console.version, (ULONG)strlen(port_console.version), 0);
        BCryptHashData(h, (PUCHAR)SAT_GAME_NAME, sizeof SAT_GAME_NAME, 0);
        if (image && size) ok = BCRYPT_SUCCESS(BCryptHashData(h, (PUCHAR)image, size, 0)); /* the bytes the file held */
        BCryptFinishHash(h, out, NET_DIGEST, 0);
        BCryptDestroyHash(h);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}


void sat_net_default_players(int n) { S.players = n; }
int sat_net_players(void)
{
    if (g_opt.seats >= 2 && g_opt.seats <= SAT_MAX_SEATS) return g_opt.seats;
    return S.players ? S.players : 2;
}

/* A room's size when the player picks it (a game's own online screen, or joining a listed room). The boot manifest and its
 * mod_digest stay as they were, so every copy of one build still lists the same rooms; only the seat count the next session
 * opens with, and the live registry's view of it, change. */
void sat_net_set_players(int n)
{
    if (n < 2) n = 2;
    if (n > SAT_MAX_SEATS) n = SAT_MAX_SEATS;
    S.players = n;
    if (!game.players) return;
    game.players = n;
    config.pred_max = SAT_G(multitap) && S.players > 2 ? -1 : 0;
    if (S.live && !S.on) np_live_refresh(&game, &config);
}

void sat_net_start(const u8 *image, u32 size)
{
    if (host_arg("--replay") || !digest(image, size, code_hash)) return;
    S.live = !g_opt.host && !g_opt.join;
    S.on = !S.live;
    S.host = !g_opt.join;
    S.pace = g_opt.pace && !host_fixed_clock(); /* a fixed clock cannot advance while the host waits */
    if (host_arg("--stop-at")) S.stop = (u32)atoi(host_arg("--stop-at"));
    S.test_frame = g_opt.test_frame;
    S.test_addr = g_opt.test_addr ? g_opt.test_addr : SAT_NET_TEST_BYTE;
    config.port = g_opt.port > 0 ? g_opt.port : SAT_NET_PORT;
    if (g_opt.host && atoi(g_opt.host) > 0) config.port = atoi(g_opt.host);
    config.join = g_opt.join;
    config.advertise = 1;
    config.delay = g_opt.delay >= 0 && g_opt.delay <= 30 ? g_opt.delay : SAT_NET_DELAY;
    config.hash_every = g_opt.every >= 0 ? g_opt.every : SAT_NET_HASH_EVERY;
    config.wait_first = g_opt.wait;
    config.test_loss = g_opt.loss, config.test_lag = g_opt.lag, config.test_jitter = g_opt.jitter;
#ifdef SAT_NET_DROP_MS
    config.drop_ms = SAT_NET_DROP_MS;
#endif
    memcpy(config.digest, code_hash, NET_DIGEST);
    memcpy(config.code_digest, code_hash, NET_DIGEST);
    if (S.on) host_window_option("--pause-unfocused", "off"), session_option("--record", "off");
}

void sat_net_started(void)
{
    if (!config.port) return;
    if (!save_state_has_provider()) {
        if (S.on) port_exit("netplay: this game has no portable checkpoint provider", PORT_EXIT_NET_FAILED);
        return;
    }
    S.players = sat_net_players();
    /* The six-way report latches all four sockets in one INTBACK.
     * Replaying speculative changes to multiple sockets can diverge.
     * Use confirmed reports while keeping portable join and resync. */
    config.pred_max = SAT_G(multitap) && S.players > 2 ? -1 : 0;
    char manifest[128];
    int n = snprintf(manifest, sizeof manifest, "seats=%d addons=%08x loads=%d cart=%d heads=%d training=%d",
                     S.players, port_addons_active_mask(), sat_cd_fast_loads, port_option("memory-cartridge"),
                     sat_heads_on, sat_team_on);
    if (sat_task_on && n > 0 && n < (int)sizeof manifest)
        n += snprintf(manifest + n, sizeof manifest - (size_t)n, " tasks=%08x", sat_task_revision());
    u32 bytes;
    const u8 *arena = sat_net_level(&bytes);
    if (n < 0 || n >= (int)sizeof manifest || !digest((const u8 *)manifest, (u32)n, config.mod_digest)) return;
    if (arena && bytes) {
        u8 h[NET_DIGEST * 2];
        memcpy(h, config.mod_digest, NET_DIGEST);
        if (!digest(arena, bytes, h + NET_DIGEST) || !digest(h, sizeof h, config.mod_digest)) return;
    }
    sat_net_game(&game);
    if (S.live) np_live_register(&game, &config);
    else if (config.port < 1 || config.port > 65534) port_exit("netplay: invalid UDP port", PORT_EXIT_NET_FAILED);
}

static void connected(NpSession *s)
{
    char at[64] = "";
    S.s = s, S.on = 1, S.host = np_is_host(s), S.tick = np_first_tick(s);
    if (S.host) np_preferred_address(at, sizeof at);
    sat_online_begin(S.host ? at : config.join);
    if (S.host) np_match_unlist(); else np_match_close(); /* sat_room.c */
    game_log_line("netplay: %d seats, player %d, first tick %u, delay %d, check every %d, lag %d jitter %d",
                  S.players, np_slot(s)+1, S.tick, np_delay(s), np_hash_every(s), config.test_lag, config.test_jitter);
}

int sat_net_poll(void)
{
    if (!game.players) return 0;
    if (S.live) {
        NpSession *next;
        if (!S.on) old_fast = sat_sys_fast(), old_det = sat_sys_det();
        while (np_live_poll(&next, &S.controller) == NP_WAIT)
            if (!sat_video_headless()) gfx_pump();
        if (!next) {
            if (S.on) {
                S.s = NULL, S.on = 0;
                sat_sys_set(sat_sys_hz(), old_fast);
                sat_sys_set_det(old_det);
                sat_net_reset();
                sat_net_backup_reset();
                g_deadline = 0;
            }
            return 0;
        }
        if (!S.s) {
            connected(next);
            sat_sys_set_det(1);
            host_window_option("--pause-unfocused", "off");
        }
    } else if (!S.s) {
        NpSession *s = np_start(&game, &config);
        if (!s) { port_exit("netplay: network unavailable", PORT_EXIT_NET_FAILED); return 0; }
        host_online_match(S.host, S.host ? "hosting" : "joining");
        if (S.host) np_set_setup(s, NULL, 0);
        else {
            int status;
            while ((status = np_join(s, 60000)) == NP_WAIT)
                if (!sat_video_headless()) gfx_pump();
            if (status != NP_GO) { port_exit(np_diagnostic(s), PORT_EXIT_NET_FAILED); return 0; }
        }
        connected(s);
    }
    return 1;
}
