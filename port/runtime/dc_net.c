/* Dreamcast Mode A. All callbacks run on the checkpoint manager fiber.
 * The portable format is a checked input replay from the first blank.
 * No native continuation, SDK pointer or decoder buffer crosses the wire. */
#include <windows.h>
#include <bcrypt.h>
#include <stdlib.h>
#include <string.h>
#include "port.h"
#include "platform.h"
#include "dc_net.h"
#include "dc_rewind.h"
#include "netplay_ui.h"
#include "port_addon.h"
#include "host.h"
#include "session.h"
#include "rewind.h"

/* HostPad carries the left stick. The host keeps the analog right stick
 * separately, so include it in predictions and confirmed input history. */
typedef struct NetPad {
    HostPad pad;
    s8 right[2];
    u16 reserved;
} NetPad;

/* Keep the four-port snapshot layout even for games with fewer playable seats. */
#if defined(PORT_PADS) && PORT_PADS >= 2 && PORT_PADS < 4
enum { ROOM_SEATS = PORT_PADS };
#else
enum { ROOM_SEATS = 4 };
#endif
typedef struct Pads {
    u32 mask;
    NetPad seat[4];
} Pads;

typedef struct Header {
    u32 version, count;
    u64 hash;
} Header;

static NpSession *room;
static NpConfig config;
static void *boot;
static Pads pads, *history;
static u32 count, capacity, next, plant;
static int registered, active, silent, direct, fixed, command_done;
static LARGE_INTEGER due, hz;

int dc_net_silent(void) { return silent; }

int dc_net_direct(void)
{
    if (!registered) {
        const char *v = host_arg("--net");
        return v && *v && strcmp(v, "off");
    }
    return direct && !command_done;
}

static Pads decode(const NpTick *t)
{
    Pads p = {0};
    p.mask = t->present & ((1u << ROOM_SEATS) - 1u);
    memcpy(p.seat, t->input, ROOM_SEATS * sizeof(NetPad));
    return p;
}

int dc_net_pads(HostPad out[HOST_PADS], u32 *mask)
{
    if (!active) return 0;
    memset(out, 0, HOST_PADS * sizeof *out);
    for (unsigned i = 0; i < 4; ++i) out[i] = pads.seat[i].pad;
    *mask = pads.mask;
    return 1;
}

void dc_pad_right_stick(u32 player, s8 *x, s8 *y)
{
    if (!active) {
        host_pad_right_stick(player, x, y);
        return;
    }
    *x = player < 4 ? pads.seat[player].right[0] : 0;
    *y = player < 4 ? pads.seat[player].right[1] : 0;
}

static void apply_pads(Pads p)
{
    HostPad out[HOST_PADS] = {0};
    pads = p;
    /* Game hooks also query held modern buttons outside the Maple poll. */
    for (unsigned i = 0; i < 4; ++i) out[i] = pads.seat[i].pad;
    input_ex_note(out);
}

static void record(const Pads *p, u32 tick)
{
    HostPad out[HOST_PADS] = {0};
    s8 sticks[HOST_PADS][2] = {0};
    for (unsigned i = 0; i < 4; ++i) {
        out[i] = p->seat[i].pad;
        memcpy(sticks[i], p->seat[i].right, sizeof sticks[i]);
    }
    session_confirmed_pads(tick, p->mask, out, sticks);
}

enum { MAX_TICKS = (64 * 1024 * 1024 - sizeof(Header)) / sizeof(Pads) };

static int reserve(u32 n)
{
    if (n > MAX_TICKS) return 0;
    if (n <= capacity) return 1;
    u32 cap = min(MAX_TICKS, n + 4096u);
    Pads *p = realloc(history, cap * sizeof *p);
    if (!p) return 0;
    history = p;
    capacity = cap;
    return 1;
}

static void confirmed(void *ctx, const NpTick *t)
{
    (void)ctx;
    Pads p = decode(t);
    if (t->tick == count + 1 && reserve(t->tick)) history[count++] = p;
    record(&p, t->tick);
}

static void step(void *ctx, const NpTick *t)
{
    (void)ctx;
    apply_pads(decode(t));
    silent = 1;
    dc_net_advance();
    silent = 0;
}

static int pack(void *ctx, u8 **out, u32 *bytes)
{
    (void)ctx;
    if (!boot || count + 1 != port_vblank_count()) return 0;
    Header h = {2, count, dc_net_hash()};
    *bytes = sizeof h + count * sizeof *history;
    *out = malloc(*bytes);
    if (!*out) return 0;
    memcpy(*out, &h, sizeof h);
    if (count) memcpy(*out + sizeof h, history, count * sizeof *history);
    return 1;
}

static int restart(void)
{
    if (!boot) return 0;
    if (!active) {
        fixed = host_fixed_clock();
        host_set_fixed_clock(1);
        session_netplay_inputs(1);
        dc_rewind_barrier();
        active = 1;
    }
    count = 0;
    due.QuadPart = 0;
    return dc_net_restore(NULL, boot);
}

static int replay(u32 until, u32 prefix)
{
    if (!prefix && !restart()) return 0;
    count = prefix;
    silent = 1;
    while (count < until) {
        apply_pads(history[count++]);
        record(&pads, count);
        dc_net_advance();
        if (!(count % 60u)) gfx_pump();
    }
    silent = 0;
    return 1;
}

static int restore_prediction(void *ctx, void *token)
{
    /* An ADX load can replace buffers under a local snapshot. Rebuild
     * the confirmed prefix instead of restoring stale decoder pointers. */
    if (dc_net_restore(ctx, token)) return 1;
    return replay(count, 0);
}

static int unpack(void *ctx, const u8 *data, u32 bytes)
{
    Header h;
    (void)ctx;
    if (bytes < sizeof h) return 0;
    memcpy(&h, data, sizeof h);
    if (h.version != 2 || h.count > MAX_TICKS || bytes != sizeof h + h.count * sizeof(Pads) ||
        !reserve(h.count)) return 0;
    u32 prefix = min(count, h.count);
    if (prefix && memcmp(history, data + sizeof h, prefix * sizeof *history)) prefix = 0;
    if (h.count) memcpy(history, data + sizeof h, bytes - sizeof h);
    for (u32 i = 0; i < h.count; i++)
        if ((history[i].mask & ~((1u << ROOM_SEATS) - 2u)) != 1u) return 0;
    prefix = active ? dc_net_recover_prefix(prefix) : 0;
    if (!replay(h.count, prefix)) return 0;
    u64 got = dc_net_hash();
    if (prefix && got != h.hash && replay(h.count, 0)) got = dc_net_hash();
    port_log("dc net: restored before tick %u hash %016llx expected %016llx\n", count + 1, got, h.hash);
    return got == h.hash;
}

static u64 hash(void *ctx, u32 tick)
{
    (void)ctx;
    if (plant && plant == tick && !np_is_host(room)) {
        /* Explicit headless test only. Alter guest memory, not the comparison. */
        ((u8 *)(uintptr_t)GUEST_RAM_BASE)[0] ^= 1u;
        port_log("dc net: planted RAM difference at %u\n", tick);
        plant = 0;
    }
    u64 value = dc_net_hash();
    if (!np_is_host(room)) dc_net_remember(tick);
    port_log("dc net: tick %u hash %016llx\n", tick, value);
    return value;
}

static void idle(void *ctx, NpWaitFor what, u32 waited)
{
    (void)ctx;
    (void)what;
    (void)waited;
    gfx_pump();
    np_wait(np_current(), 2);
}

static void log_net(void *ctx, const char *line)
{
    (void)ctx;
    port_log("%s\n", line);
}

static const NpGame game = {
    .players = ROOM_SEATS, .input_size = sizeof(NetPad), .tick_word = "blank",
    .hash = hash, .idle = idle, .log = log_net, .confirmed = confirmed,
    .rollback = {dc_net_capture, restore_prediction, dc_net_release, step, NULL, pack, unpack}
};

void dc_net_init(void)
{
    direct = dc_net_direct();
    if (!console_rewind_ops || session_replaying() || host_fast_until()) {
        if (direct) port_exit("netplay needs parked fibers and live input", PORT_EXIT_FAILED);
        return;
    }
    BCRYPT_ALG_HANDLE sha;
    u32 size, mask = port_addons_active_mask();
    const u8 *data = port_boot_image(&size);
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&sha, BCRYPT_SHA256_ALGORITHM, NULL, 0))) return;
    int ok = BCRYPT_SUCCESS(BCryptHash(sha, NULL, 0, (PUCHAR)PORT_GAME_ID, sizeof PORT_GAME_ID, config.digest, NET_DIGEST)) &&
             BCRYPT_SUCCESS(BCryptHash(sha, NULL, 0, (PUCHAR)data, size, config.code_digest, NET_DIGEST)) &&
             BCRYPT_SUCCESS(BCryptHash(sha, NULL, 0, (PUCHAR)&mask, sizeof mask, config.mod_digest, NET_DIGEST));
    BCryptCloseAlgorithmProvider(sha, 0);
    if (!ok) return;
    const char *v = host_arg("--net-port");
    config.port = v ? atoi(v) : 27840;
    if (config.port < 1 || config.port > 65534) port_exit("invalid --net-port", PORT_EXIT_FAILED);
    config.delay = 3;
    config.hash_every = 60;
    config.advertise = 1;
    if (direct) {
        v = host_arg("--net");
        config.join = strcmp(v, "on") && strcmp(v, "host") ? v : NULL;
        config.wait_first = host_arg("--net-wait") != NULL;
        if (host_headless() && (v = host_arg("--net-plant")) != NULL) plant = (u32)strtoul(v, NULL, 10);
        if (host_headless() && (v = host_arg("--net-lag")) != NULL) config.test_lag = atoi(v);
        if (host_headless() && (v = host_arg("--net-jitter")) != NULL) {
            char *end;
            unsigned long ms = strtoul(v, &end, 10);
            if (*v < '0' || *v > '9' || *end || ms > 1000)
                port_exit("invalid --net-jitter (expected 0..1000 ms)", PORT_EXIT_FAILED);
            config.test_jitter = (int)ms;
        }
    }
    QueryPerformanceFrequency(&hz);
    np_live_register(&game, &config);
    registered = 1;
}

static void stats(void)
{
    NpTelemetry t;
    NpSummary summary;
    np_telemetry(room, &t);
    np_summary(room, &summary);
    port_log("dc net: seat %d tick %u peers %u mask %x matched %u rollbacks %u resyncs %u\n",
             np_slot(room) + 1, next - 1, t.peers, pads.mask, summary.checks_matched, t.rollbacks, t.resyncs);
}

static void disconnect(void)
{
    if (direct && room) {
        np_leave(room, 150);
        np_close(room, 0);
        host_online_match(0, NULL);
        command_done = 1;
    }
    room = NULL;
    dc_net_forget();
    if (active) {
        host_set_fixed_clock(fixed);
        session_netplay_inputs(0);
        dc_audio_restored();
        active = 0;
    }
}

void dc_net_shutdown(void)
{
    if (!registered) return;
    if (room) stats();
    disconnect();
    np_live_register(NULL, NULL);
    dc_net_release(NULL, boot);
    boot = NULL;
    free(history);
    history = NULL;
    registered = 0;
}

static void pace(void)
{
    if (fixed) return;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (now.QuadPart - due.QuadPart > hz.QuadPart / 10) due = now;
    while (due.QuadPart > now.QuadPart) {
        gfx_pump();
        Sleep(1);
        QueryPerformanceCounter(&now);
    }
    due.QuadPart += hz.QuadPart / PORT_VBLANK_HZ;
}

int dc_net_poll(void)
{
    if (!registered || command_done) return 0;
    if (!boot && port_vblank_count() == 1) {
        size_t bytes = 0;
        boot = dc_net_capture(NULL, 1, &bytes);
    }
    if (!boot) {
        if (direct) port_exit("netplay initial checkpoint unavailable", PORT_EXIT_FAILED);
        port_log("dc net: first blank was unsafe, no portable replay available\n");
        np_live_register(NULL, NULL);
        registered = 0;
        return 0;
    }
    int controller = 0, starting = !room;
    if (direct) {
        if (starting) {
            room = np_start(&game, &config);
            if (!room) port_exit("netplay could not open the room", PORT_EXIT_FAILED);
            host_online_match(np_is_host(room), "connecting");
            if (np_is_host(room)) np_set_setup(room, NULL, 0);
            else {
                int rc;
                while ((rc = np_join(room, 15000)) == NP_WAIT) gfx_pump();
                if (rc != NP_GO) port_exit(np_diagnostic(room), PORT_EXIT_FAILED);
            }
        }
    } else {
        while (np_live_poll(&room, &controller) == NP_WAIT) gfx_pump();
        if (!room) {
            if (active) disconnect();
            return 0;
        }
    }
    if (starting) {
        if (np_is_host(room) && !restart()) port_exit("netplay initial checkpoint unavailable", PORT_EXIT_FAILED);
        next = np_first_tick(room);
    }
    pace();
    HostPad local[HOST_PADS] = {0};
    host_pads_read(local);
    NetPad input = {0};
    input.pad = local[controller];
    host_pad_right_stick((u32)controller, &input.right[0], &input.right[1]);
    NpTick t = {0};
    if (np_tick(room, next, &input, &t) != NP_GO) {
        port_log("dc net: %s\n", np_diagnostic(room));
        if (direct) port_exit("netplay stopped", PORT_EXIT_FAILED);
        while (np_live_poll(&room, &controller) == NP_WAIT) gfx_pump();
        disconnect();
        return 0;
    }
    apply_pads(decode(&t));
    next++;
    if (!(t.tick % 60)) stats();
    return 1;
}
