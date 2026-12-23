/* Xbox Mode A. The game thread enters here with every guest fiber parked.
 * A controller record includes both sticks. Never read a local stick for a
 * remote seat, even when the title polls a second time in one Swap. */
#include <windows.h>
#include <bcrypt.h>
#include <stdlib.h>
#include <string.h>
#include "xbp.h"
#include "xbp_net.h"
#include "rewind.h"
#include "xbp_local.h"
#include "xbp_display.h"
#include "xbp_rewind_internal.h"
#include "xbp_d3d_written.h"
#include "netplay_ui.h"
#include "host.h"
#include "present.h"
#include "port_addon.h"
#include "session.h"

#ifdef RW_FIBERS
void xbp_net_threads(RwState *s);
#endif

typedef struct XboxInput {
    HostPad pad;
    s8 right[2];
    s8 motion[2]; /* optional relative motion in the two reserved bytes */
} XboxInput;
_Static_assert(sizeof(XboxInput) == 12, "Xbox input wire layout");

static NpSession *room;
static NpConfig settings = {.port = 27840, .delay = 3, .hash_every = 60, .pred_max = -1};
static NpTick current;
static u32 next, finish, plant;
static int realtime, scripted, registered, controller, catching_up;

static void room_event(void *ctx, const NpEvent *ev)
{
    (void)ctx;
    if (ev->kind == NP_EV_CAUGHT_UP) catching_up = 0;
}

static void log_line(void *ctx, const char *line)
{
    (void)ctx;
    port_log("%s\n", line);
}

static void wait_pump(void *ctx, NpWaitFor why, u32 ms)
{
    (void)ctx;
    (void)why;
    (void)ms;
    gfx_pump_mine();
    Sleep(1);
}

static void decode(const NpTick *tick, HostPad *pads, s8 sticks[][2])
{
    for (unsigned i = 0; i < 4; ++i) {
        XboxInput in;
        memcpy(&in, tick->input + i * sizeof in, sizeof in);
        pads[i] = in.pad;
        if (sticks) memcpy(sticks[i], in.right, 2);
    }
}

static void confirmed(void *ctx, const NpTick *tick)
{
    (void)ctx;
    HostPad pads[HOST_PADS] = {0};
    s8 sticks[HOST_PADS][2] = {0};
    decode(tick, pads, sticks);
    session_confirmed_pads(xbp_frame_number(), tick->present, pads, sticks);
}

int xbp_net_active(void) { return room != NULL; }
int xbp_net_seat(void) { return room ? np_slot(room) : -1; }

int xbp_net_catching_up(void) { return catching_up; }

void xbp_net_motion(u32 seat, s8 motion[2])
{
    XboxInput in = {0};
    if (room && seat < 4 && (current.present & (1u << seat)))
        memcpy(&in, current.input + seat * sizeof in, sizeof in);
    memcpy(motion, in.motion, sizeof in.motion);
}

u32 xbp_net_pads(HostPad *pads)
{
    decode(&current, pads, NULL);
    return current.present;
}

void xbp_net_right(u32 seat, s8 *x, s8 *y)
{
    XboxInput in;
    memcpy(&in, current.input + seat * sizeof in, sizeof in);
    *x = in.right[0];
    *y = in.right[1];
}

static int digest(const void *p, u32 bytes, u8 out[32])
{
    return BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, NULL, 0, (PUCHAR)p, bytes, out, 32));
}

#include "xbp_net_state.h"

/* Online play owns write-watch until leaving restores the local boot
 * checkpoint and rebases rewind. Hash changed blocks, then the whole
 * ordered hash table, including blocks untouched since the first check. */
static int seeded;
static int memory_digest(u8 out[32])
{
    enum { BLOCK = 16384, COUNT = NET_IMAGE / BLOCK };
    static u8 hashes[COUNT][32];
    static void *pages[XBP_RAM_SIZE / 4096];
    u8 *base[] = {xbp_mem, xbp_vm, xbp_mmio};
    u8 changed[XBP_RAM_SIZE / BLOCK];
    u32 offset = 0;
    for (unsigned i = 0; i < 3; ++i) {
        u32 n = i == 2 ? RW_MMIO_SIZE : XBP_RAM_SIZE;
        ULONG granularity = 0;
        ULONG_PTR count = n / 4096;
        static u32 ww_since[3];
        size_t listed = count;
        int shared = xbp_ww_since(base[i], n, &ww_since[i], pages, &listed), full;
        if (shared >= 0) full = shared || !seeded, count = listed;
        else full = GetWriteWatch(WRITE_WATCH_FLAG_RESET, base[i], n, pages, &count, &granularity) ||
                    granularity != 4096 || !seeded;
        memset(changed, full, sizeof changed);
        if (!full) for (ULONG_PTR j = 0; j < count; ++j)
            changed[((u8 *)pages[j] - base[i]) / BLOCK] = 1;
        for (u32 j = 0; j < n / BLOCK; ++j)
            if (changed[j] && !digest(base[i] + j * BLOCK, BLOCK, hashes[offset + j])) return 0;
        offset += n / BLOCK;
    }
    seeded = 1;
    return digest(hashes, sizeof hashes, out);
}

static u64 state_hash(void *ctx, u32 tick)
{
    (void)ctx;
    (void)tick;
    u8 sha[2][32], combined[32];
    u64 hash;
    RwState threads = {0};
#ifdef RW_FIBERS
    xbp_net_threads(&threads);
#endif
    xbp_net_calls(&threads);
    rw_cpu(&threads);
    rw_bytes(&threads, host_virt_ptr(), sizeof *host_virt_ptr());
    int ok = !threads.failed && digest(threads.data, (u32)threads.pos, sha[1]);
    free(threads.data);
    if (!ok || !memory_digest(sha[0]) || !digest(sha, sizeof sha, combined))
        xbp_stop("online", "cannot hash guest state", tick);
    memcpy(&hash, combined, sizeof hash);
    return hash;
}

static int identity(void)
{
    char manifest[4096] = {0};
    size_t used = 0;
    for (unsigned i = 0; i < PORT_ADDONS_MAX; ++i) {
        const PortAddon *a = port_addon_info(i);
        if (!a) break;
        /* A room must agree on gameplay hooks before its first guest tick.
         * Display choices and local pad routing remain peer-local. */
        int enabled = (a->flags & PORT_ADDON_NETPLAY) && port_addon_enabled(a->name);
        int n = _snprintf_s(manifest + used, sizeof manifest - used, _TRUNCATE, "%s%s\n",
                            a->name, enabled ? "=on" : "");
        if (n < 0) return 0;
        used += (size_t)n;
    }
    if (!digest(manifest, (u32)used, settings.mod_digest) ||
        !digest(xbp_disc_digest, 64, settings.digest)) return 0;
    wchar_t path[MAX_PATH];
    DWORD len = GetModuleFileNameW(NULL, path, MAX_PATH);
    if (!len || len >= MAX_PATH) return 0;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    DWORD bytes = GetFileSize(file, NULL);
    HANDLE mapping = CreateFileMappingW(file, NULL, PAGE_READONLY, 0, 0, NULL);
    const void *image = mapping ? MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0) : NULL;
    int ok = image && bytes != INVALID_FILE_SIZE && digest(image, bytes, settings.code_digest);
    if (image) UnmapViewOfFile(image);
    if (mapping) CloseHandle(mapping);
    CloseHandle(file);
    return ok;
}

int xbp_net_option(const char *arg, const char *v)
{
    if (strncmp(arg, "--xbox-net-", 11)) return 0;
    if (!v || !*v) return -1;
    if (!strcmp(arg, "--xbox-net-join")) settings.join = v;
    else {
        char *end;
        unsigned long n = strtoul(v, &end, 10);
        if (*end || n > 0x7fffffffu) return -1;
        if (!strcmp(arg, "--xbox-net-host") && n && n <= 65535) settings.port = (int)n;
        else if (!strcmp(arg, "--xbox-net-jitter") && n <= 250) settings.test_jitter = (int)n;
        else if (!strcmp(arg, "--xbox-net-realtime") && n <= 1) realtime = (int)n;
        else if (!strcmp(arg, "--xbox-net-frames") && n) finish = n;
        else if (!strcmp(arg, "--xbox-net-plant") && n) plant = n;
        else return -1;
    }
    if (!strcmp(arg, "--xbox-net-host") || !strcmp(arg, "--xbox-net-join")) {
        if (scripted == 2) return -1;
        scripted = 2;
    } else if (!scripted) scripted = 1;
    return 2;
}

int xbp_net_init(void)
{
    np_ui_title(xbp_game_name);
#ifndef RW_FIBERS
    return !scripted;
#else
    NpGame game = {.players = 4, .input_size = sizeof(XboxInput), .tick_word = "frame",
                   .hash = state_hash, .idle = wait_pump, .log = log_line, .confirmed = confirmed};
    if (scripted && (scripted != 2 || !g_gfx.headless || !xbp_deterministic_clock || !finish || session_replaying())) return 0;
    /* Windowless LAN-only Blitz walkthrough. Capture the same local boot as play. */
    int ui_test = g_gfx.headless && !scripted && rw_enabled && !host_fixed_clock() && !session_replaying() &&
                  port_addon_enabled("deathrow_online_ui") &&
                  GetEnvironmentVariableA("XBP_BLITZ_UI_TEST", NULL, 0);
    if (ui_test) xbp_state_active = -1;
    if (!scripted && ((g_gfx.headless && !ui_test) || session_replaying() || !rw_enabled)) return 1;
    if (!identity()) return !scripted;
    settings.drop_ms = 90000;
    if (!scripted) {
        /* A fresh guest cannot restore a running host's native fibers.
         * Replay confirmed inputs from boot until the host admits its seat. */
        game.event = room_event;
        np_live_register(&game, &settings);
        registered = 1;
        return 1;
    }
    if (plant && (!settings.join || plant >= finish || plant % settings.hash_every)) return 0;
    /* Scripted checks start together and can repair matching continuations. */
    game.rollback.pack = pack_state;
    game.rollback.unpack = unpack_state;
    settings.wait_first = 1;
    settings.test_lag = settings.test_jitter;
    room = np_start(&game, &settings);
    if (!room) return 0;
    rewind_online_room(1); /* Scrub: history is read only in a scripted room too */
    if (np_is_host(room)) np_set_setup(room, NULL, 0);
    else {
        int rc;
        while ((rc = np_join(room, 90000)) == NP_WAIT) wait_pump(NULL, NP_WAIT_HOST, 0);
        if (rc != NP_GO) return 0;
    }
    next = np_first_tick(room);
    session_netplay_inputs(1);
    return 1;
#endif
}

void xbp_net_shutdown(void)
{
    if (registered) np_live_register(NULL, NULL);
    if (scripted && room) np_close(room, 250), rewind_online_room(0);
    session_netplay_inputs(0);
    registered = 0;
    catching_up = 0;
    room = NULL;
}

static void complete(void)
{
    u64 hash = state_hash(NULL, next);
    int ok = np_confirm(room) == NP_GO && np_barrier(room, next, hash, 30000) == NP_GO;
    NpSummary stats;
    NpTelemetry info;
    np_summary(room, &stats);
    np_telemetry(room, &info);
    port_log("xbox online: seat=%d ticks=%u hash=%016llx checks=%u resyncs=%u jitter=%d barrier=%d\n",
             np_slot(room), next - 1, hash, stats.checks_matched, info.resyncs, settings.test_jitter, ok);
    port_exit("Xbox network run complete", ok && hash && (current.present & 2u) && (!plant || info.resyncs) ? 0 : 1);
}

static void advance(void)
{
    XboxInput local = {0};
    HostPad pads[HOST_PADS] = {0};
    if (scripted && next > finish) complete();
    if (plant && next == plant) {
        xbp_mmio[RW_MMIO_SIZE - 1] ^= 1;
        port_log("xbox online: injected guest MMIO bit error at tick %u\n", next);
    }
    host_pads_read(pads);
    local.pad = pads[controller];
    host_pad_right_stick((u32)controller, &local.right[0], &local.right[1]);
    if (xbp_local.input) xbp_local.input(NULL, &local.pad, local.motion);
    if (xbp_local.screen_input) xbp_local.screen_input(NULL, &local.pad, local.motion);
    if (np_tick(room, next, &local, &current) == NP_GO) ++next;
    else {
        port_log("xbox online: %s at tick %u\n", np_diagnostic(room), next);
        if (scripted) port_exit("Xbox network run stopped", 1);
    }
}

#include "xbp_net_pace.h"

/* A live room gets a fresh profile. Neither peer's saves, music nor
 * cache entries may affect startup or be sent in a repair image. */
static void start_room(void)
{
    seeded = 0;
    deadline = earliest = 0;
    last_slot = 0;
    u8 random[32];
    char profile[65];
    xbp_net_restart(1);
    if (!BCRYPT_SUCCESS(BCryptGenRandom(NULL, random, sizeof random, BCRYPT_USE_SYSTEM_PREFERRED_RNG)) ||
        !xbp_sha256(random, sizeof random, profile) || !xbp_net_disk(profile))
        xbp_stop("online", "cannot create private match profile", 0);
    session_netplay_inputs(1);
    current = (NpTick){0};
}

/* The UI owns the room. Host at boot until Return to game. */
void xbp_net_boundary(void)
{
    if (scripted) { advance(); return; }
    NpSession *live = NULL;
    int prepared = 0;
    while (np_live_poll(&live, &controller) == NP_WAIT) {
        if (!prepared) { start_room(); prepared = 1; }
        wait_pump(NULL, NP_WAIT_HOST, 0);
    }
    if (live && live != room) {
        if (!prepared) start_room();
        prepared = 1;
        next = np_first_tick(live);
        while (live && np_is_host(live) && np_ui_wanted()) {
            present_show();
            xbp_net_pace(1);
            np_live_poll(&live, &controller);
        }
    }
    if (!live && (room || prepared)) {
        session_netplay_inputs(0);
        xbp_net_restart(0);
        xbp_net_disk(NULL);
    }
    if (room != live) catching_up = live && !np_is_host(live);
    room = live;
    if (room) advance();
}

void ma_poll(void);
int ma_active(void);

void xbp_net_poll(void)
{
    pace_headless();
    ma_poll();
    if (ma_active()) return;
    if (scripted && next == 1) advance(); /* admission precedes the first dispatch */
    else if ((registered || scripted) && !xbp_state_loading) xbp_state_network();
}
