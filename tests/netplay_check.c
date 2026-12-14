/* Based on the retired netplay_check deterministic game. Build on Windows
 * with /std:c11 /W4 /WX /Iport/base and base/{np_*.c,net*.c,save_state.c,session*.c}.
 * netplay_check [players=4] [ticks=600] [impair=0] [port=37840] [legacy=0]
 * Or run "build-host PORT" and "build-client PORT" from two different builds. */
#include <winsock2.h>
#include <windows.h>
#include "np_nat.h"
#include "port_addon.h"
#include "save_state.h"
#include "np_discover.h"
#include "np_internal.h"
int port_extra_drawing(void) { return 0; }
int input_live(void) { return 0; }
void port_log(const char *fmt, ...) { (void)fmt; }
int console_lockstep_pad(HostPad *p) { (void)p; return 0; }
int console_lockstep_time(HostTime *t) { (void)t; return 0; }
s32 console_lockstep_timer(s32 t) { return t; }
int port_options_pick(int t, int i) { (void)t; (void)i; return 0; }

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %d %s\n", __LINE__, #x); exit(1); } } while (0)

typedef struct Copy {
    int id;
    NpSession *s;
    uint64_t state;
    uint32_t caught, tick, recorded, first, buckets[2], events, latest, inputs, loaded;
    NpTelemetry stats;
    NpSummary summary;
    ULONGLONG repair;
} Copy;

static Copy copies[4];
static int players, impaired, port, legacy_mode;
static uint32_t ticks, plant;
static volatile LONG progress, finished, listening;
static __declspec(thread) Copy *local;
static __declspec(thread) uint32_t addons;
const PortConsole port_console = {"test", "Loopback", "Test game", "v2", 320, 240, 30, 0, 0, NULL};
const ConsoleRewindOps *console_rewind_ops;
uint32_t port_vblank_count(void) { return local->tick; }
uint32_t port_addons_active_mask(void) { return addons; }

static const char *identity(void) { return "loopback"; }
static uint8_t extra[4096];
static int save(SaveStateOut *out) {
    return save_state_block(out, "state", 1, &local->state, sizeof local->state) &&
           save_state_block(out, "bytes", 1, extra, sizeof extra);
}
static int load(const SaveStateIn *in) {
    uint32_t n;
    const uint8_t *b = save_state_find(in, "state", 1, &n);
    if (!b || n != sizeof local->state) return 0;
    memcpy(&local->state, b, n);
    local->loaded++;
    return 1;
}
static const SaveStateProvider provider = {identity, save, load};

s32 session_timer(s32);
static void step(void *ctx, const NpTick *t) {
    Copy *c = ctx;
    uint64_t v = c->state ^ t->tick ^ ((uint64_t)t->present << 48);
    for (int i = 0; i < players; i++) v = v * UINT64_C(1099511628211) ^ t->input[i];
    c->state = v;
    if (session_inputs_deferred()) {
        HostTime time = {0};
        SessionEvents e = {"x", 1};
        session_timer((s32)t->present);
        session_time(&time);
        session_save_read("test", &time, sizeof time, 1);
        session_clock(0, t->present, 0);
        session_events_read(&e);
    }
}

static void record(void *ctx, const NpTick *t) { CHECK(++((Copy *)ctx)->recorded == t->tick); }
static uint64_t hash(void *ctx, uint32_t f) { (void)f; return ((Copy *)ctx)->state; }

static void log_line(void *ctx, const char *line) {
    Copy *c = ctx;
    if (GetEnvironmentVariableA("NP_VERBOSE", NULL, 0) || strstr(line, "resync")) printf("[%d] %s\n", c->id, line);
}

static void joined(void *ctx, const NpEvent *ev) {
    if (ev->kind == NP_EV_CAUGHT_UP) ((Copy *)ctx)->caught = ev->tick;
}
static const char *target;
static NpSession *start(Copy *c, const PortAddonNetOps *ops, int mismatch, int legacy) {
    NpConfig cfg = {0};
    NpGame g = {0};
    g.ctx = c, g.players = players, g.input_size = 1, g.log = log_line;
    g.addon = ops, g.event = joined;
    if (!ops) {
        g.hash = hash;
        g.confirmed = record;
        g.rollback.step_silent = step, g.rollback.portable_ram = !legacy;
    }
    cfg.join = c->id ? (target ? target : "127.0.0.1") : NULL;
    cfg.port = port, cfg.delay = 3, cfg.hash_every = 100, cfg.wait_first = 1;
    cfg.advertise = !ops && !legacy;
    cfg.code_digest[0] = mismatch == 1, cfg.mod_digest[0] = mismatch == 2;
    if (ops) cfg.test_lag = 15;
    if (impaired && !mismatch) cfg.test_loss = 15, cfg.test_lag = 60, cfg.test_jitter = 25;
    local = c;
    addons = mismatch == 3 ? 1u : 0;
    CHECK((c->s = np_start(&g, &cfg)) != NULL && (!legacy || (!c->s->portable && !c->s->pred_max)));
    if (!c->id) np_set_setup(c->s, "v2", 3);
    return c->s;
}

static DWORD WINAPI play(void *arg) {
    Copy *c = arg;
    if (c->id) while (!listening) Sleep(1);
    if (c->id == players-1 && players > 2) while (progress < 25) Sleep(1);
    NpSession *s = start(c, NULL, 0, legacy_mode);
    if (!c->id) InterlockedExchange(&listening, 1);
    if (c->id) {
        int r;
        while ((r = np_join(s, 30000)) == NP_WAIT) {}
        uint32_t n;
        CHECK(r == NP_GO && np_setup(s, &n) && n == 3);
    }
    c->first = np_first_tick(s), c->recorded = c->first-1;
    uint32_t initial = s->resyncs;
    for (uint32_t f = c->first; f <= ticks; f++) {
        NpTick t;
        uint8_t input = (uint8_t)(f*7 + (uint32_t)c->id*13);
        c->tick = f;
        if (impaired && f == 125 && c->id == 1) np_test_blackout(s, 500);
        if (f == plant && c->id == 1) {
            CHECK(np_confirm(s) == NP_GO);
            c->state ^= 0x8000;
            c->repair = GetTickCount64();
        }
        CHECK(np_tick(s, f, &input, &t) == NP_GO);
        if (plant && c->id == 1 && f >= plant && s->resyncs > initial && c->repair > 1000)
            c->repair = GetTickCount64() - c->repair;
        step(c, &t);
        if (!c->id) InterlockedExchange(&progress, (LONG)f);
        if (!c->id && players > 2 && f == 26) Sleep(250);
        if (f == 300 || f == ticks) {
            CHECK(np_confirm(s) == NP_GO);
            if (f == 300 && c->id == 1) Sleep(500);
            CHECK(np_barrier(s, 42, c->state, 15000) == NP_GO);
        }
    }
    np_telemetry(s, &c->stats), np_summary(s, &c->summary);
    InterlockedIncrement(&finished);
    while (finished < players) Sleep(1);
    np_close(s, 3000);
    return 0;
}

static int bucket_pack(void *ctx, uint8_t b, int full, void *out, uint32_t cap) {
    CHECK(full && cap >= 4);
    memcpy(out, &((Copy *)ctx)->buckets[b], 4);
    return 4;
}
static void bucket_unpack(void *ctx, uint8_t b, const void *data, uint32_t len) {
    CHECK(len == 4);
    memcpy(&((Copy *)ctx)->buckets[b], data, 4);
}
static void apply(void *ctx, uint32_t tick, uint8_t ch, uint16_t kind, const void *p, uint32_t len) {
    Copy *c = ctx;
    CHECK(len == 1);
    if (ch == NP_CHAN_EVENT) CHECK(kind == ++c->events);
    if (ch == NP_CHAN_STATE) {
        CHECK(tick > c->latest && np_chan_stamp(c->s)->entity == 7);
        c->latest = c->buckets[0] = tick;
    }
    if (ch == NP_CHAN_INPUT) { CHECK(*(const uint8_t *)p == (uint8_t)tick); c->inputs++; }
}
static const PortAddonNetOps ops = {2, 0, NULL, apply, NULL, bucket_pack, bucket_unpack};

static void channels(void) {
    Copy a = {0}, b = {1};
    a.buckets[0] = 111, a.buckets[1] = 222;
    NpSession *h = start(&a, &ops, 0, 0);
    np_chan_pump(h, 119);
    NpSession *j = start(&b, &ops, 0, 0);
    int r;
    do { np_chan_pump(h, 119); r = np_join(j, 15000); } while (r == NP_WAIT);
    CHECK(r == NP_GO && np_first_tick(j) == 120);
    np_chan_pump(h, 120);
    for (uint32_t t = 121; t <= 300; t++) {
        uint8_t cmd = (uint8_t)t;
        if (t == 172) { CHECK(b.buckets[1] == 222); b.buckets[1] = 999; }
        if (t < 130) CHECK(np_chan_send_event(h, t, (uint16_t)(t-120), &cmd, 1));
        CHECK(np_chan_send_input(j, t, &cmd));
        a.buckets[0] = t;
        CHECK(np_chan_send_state(h, t, 0, 7, 3, 1, &cmd, 1));
        np_chan_pump(h, t);
        np_chan_pump(j, t);
        Sleep(impaired ? 20 : 3);
    }
    for (int i = 0; i < 100 && b.latest < 300; i++) { np_chan_pump(j, 300); Sleep(10); }
    uint8_t stale[21] = {M_BUCKET,150};
    w64(stale+5,np_crc64(0,&(uint32_t){150},4)); /* report made before the bucket 1 repair */
    L(h); np_channel_recv(h,0,stale,sizeof stale,1); U(h);
    np_chan_pump(h,301);
    np_telemetry(h, &a.stats);
    printf("Mode B baselines=%u ordered=%u latest=%u inputs=%u\n", a.stats.resyncs, b.events, b.latest, a.inputs);
    CHECK(a.stats.resyncs == 3 && b.events == 9 && b.latest > 100 && a.inputs > 100);
    CHECK(!memcmp(a.buckets, b.buckets, sizeof b.buckets));
    np_close(j, 1500), np_close(h, 1500);
}

/* Eight ticks of one-way lag with delay three. Keep every slot occupied
 * across hash ticks, then force a correction with speculative .ptrec reads. */
static void window(void) {
    Copy c = {1};
    NpSession *s = start(&c,NULL,0,0);
    s->slot = 1, s->every = 2, s->timeout = 50, s->newest = 3;
    NpTick t;
    uint8_t zero = 0;
    for (uint32_t f = 1; f <= 99; f++) {
        if (f <= 3) s->flags[f] = 1, s->present[f] = 3;
        if (f >= 12) s->flags[f-8] = 1, s->present[f-8] = 3;
        CHECK(np_tick(s,f,&zero,&t) == NP_GO && s->ready == (f > 3));
        step(&c,&t);
    }
    CHECK(c.caught == 4 && s->confirmed == 91 && !s->waits && !s->rollbacks && s->h_last == 45);
    for (uint32_t f = 92; f <= 99; f++) s->flags[f] = 1, s->present[f] = 3;
    session_netplay_inputs(1);
    CHECK(np_tick(s,100,&zero,&t) == NP_GO);
    SessionCursor predicted, after;
    step(&c,&t), session_cursor(&predicted);
    CHECK(predicted.timer == 3 && predicted.events && predicted.len[1] && predicted.len[2] && predicted.len[3]);
    s->flags[100] = 1, s->present[100] = 1;
    CHECK(np_confirm(s) == NP_GO && s->rollbacks == 1 && c.recorded == 100);
    session_cursor(&after);
    CHECK(after.timer == 1 && !memcmp(after.len, predicted.len, sizeof after.len));
    CHECK(after.clive && after.clock[0] == 1 && !after.events && after.bytes + predicted.events == predicted.bytes);
    char file[MAX_PATH];
    CHECK(GetTempFileNameA(".", "rec", 0, file) && session_write(file,"test") && session_load(file) && !remove(file));
    CHECK(session_marked("clock1") && !session_marked("events1"));
    session_netplay_inputs(0);
    CHECK(np_barrier(s,1,1,0) == NP_STOP && np_end(s) == NP_END_BARRIER);
    np_close(s,0);
}

static void packets(void) {
    uint8_t req[20], b[32] = {1,1,0,12}, pmp[12], reply[16] = {0,129};
    np_stun_request(req);
    CHECK(req[1] == 1 && req[4] == 0x21 && req[7] == 0x42);
    memcpy(b+4,req+4,16);
    b[21] = 32, b[23] = 8, b[25] = 1;
    uint8_t addr[] = {0x1f,0x90,192,0,2,1};
    for (int i = 0; i < 6; i++) b[26+i] = addr[i]^req[4+(i<2 ? i : i-2)];
    NpCode code = {0};
    CHECK(np_stun_reply(b,32,req,&code.wan) && ntohs(code.wan.port) == 8080 && ntohl(code.wan.ip) == 0xc0000201);
    b[8] ^= 1;
    CHECK(!np_stun_reply(b,32,req,&code.wan));
    np_pmp_request(pmp,htons(1234),htons(1235),600);
    memcpy(reply+8,pmp+4,8);
    CHECK(np_pmp_reply(reply,16,htons(1234),&code.lan.port) && ntohs(code.lan.port) == 1235);
    char xml[1024], service[96], path[512];
    CHECK(np_igd_service("<service>urn:schemas-upnp-org:service:WANIPConnection:1<controlURL>/ctl</controlURL></service>",service,path));
    CHECK(!strcmp(path,"/ctl") && np_igd_action(xml,sizeof xml,service,"192.168.1.2",1234,1) && strstr(xml,"AddPortMapping"));
    CHECK(np_igd_action(xml,sizeof xml,service,"192.168.1.2",1234,0) && strstr(xml,"DeletePortMapping"));
    Copy a = {0}, c = {1};
    NpSession *h = start(&a,NULL,0,0);
    char join[64], back[64];
    CHECK(np_join_code(h,join,sizeof join) && np_code_decode(join,&code));
    code.lan.ip = htonl(INADDR_LOOPBACK);
    CHECK(np_code_encode(&code,join,sizeof join));
    target = join;
    NpSession *j = start(&c,NULL,0,0);
    target = NULL;
    CHECK(np_join_code(j,back,sizeof back) && np_punch(h,back));
    back[5] = '!';
    CHECK(!np_punch(h,back));
    uint8_t partial[18] = {M_RESYNC_STATE,9,0,0,0,32,0,0,0,32};
    int r = NP_WAIT, interrupted = 0;
    for (int i = 0; i < 500 && r == NP_WAIT; i++) {
        L(j);
        if (j->peer[0].up && !interrupted) {
            interrupted = 1;
            np_state_recv(j,partial,sizeof partial);
            j->t.close_peer(j->t.self,0);
        }
        U(j);
        r = np_join(j,3000);
        if (interrupted && !j->state) break;
    }
    CHECK(interrupted && r == NP_WAIT && !j->state);
    L(j); np_state_recv(j,partial,sizeof partial); U(j);
    do { local = &a; np_service(h); local = &c; r = np_join(j,3000); } while (r == NP_WAIT);
    CHECK(r == NP_GO && c.loaded == 1 && !j->state);
    np_telemetry(h,&a.stats);
    CHECK(a.stats.peers == 1);
    L(h);
    CHECK(np_check(h,100,42) == NP_GO && !h->matched);
    uint8_t m[14] = {M_HASH,1,0,0,0,1,42};
    on_msg(h,0,m,sizeof m,1);
    CHECK(h->matched == 1);
    U(h);
    CHECK(np_barrier(h,1,1,0) == NP_STOP && np_end(h) == NP_END_BARRIER);
    np_close(j,0), np_close(h,0);
}

static void parity(void) {
    Copy a = {0}, b = {1};
    NpSession *h = start(&a, NULL, 0, 0);
    NpDiscovery *scan = np_discover_open(port, 0);
    NpRoom rooms[4];
    int found = 0;
    for (int i = 0; !found && i < 100; i++) found = np_discover_poll(scan, rooms, 4), Sleep(5);
    CHECK(found == 1 && !strcmp(rooms[0].game, port_console.game));
    np_discover_close(scan);
    for (int i = 1; i <= 3; i++) {
        const char *why[] = {"", "Code", "Mod", "add-ons"};
        NpSession *j = start(&b, NULL, i, 0);
        int r;
        while ((r = np_join(j, 5000)) == NP_WAIT) {}
        CHECK(r == NP_STOP && np_end(j) == NP_END_REFUSED && strstr(np_diagnostic(j), why[i]));
        np_close(j, 500);
    }
    CHECK(np_turned_away(h) == 3);
    NpTransport probe = {0};
    uint8_t dg[NET_DIGEST] = {0};
    CHECK(!np_knock(&probe,"127.0.0.1",port,dg,NULL,NULL));
    h->timeout = 50;
    NetState state = NET_IDLE;
    for (int i = 0; i < 200 && state != NET_CLOSED; i++) {
        np_service(h);
        probe.lock(probe.self); state = probe.state(probe.self,0); probe.unlock(probe.self);
        Sleep(3);
    }
    CHECK(state == NET_CLOSED);
    probe.stop(probe.self);
    np_close(h, 0);
}

static int check_build(int host, int udp) {
    Copy c = {!host};
    players = 2, port = udp;
    NpSession *s = start(&c, NULL, 0, 0);
    if (host) {
        ULONGLONG deadline = GetTickCount64() + 15000;
        while (!np_turned_away(s) && GetTickCount64() < deadline) np_wait(s, 10);
        CHECK(np_turned_away(s) == 1);
    } else {
        int r;
        while ((r = np_join(s, 10000)) == NP_WAIT) {}
        CHECK(np_end(s) == NP_END_REFUSED && strstr(np_diagnostic(s), "build"));
        puts(np_diagnostic(s));
    }
    np_close(s, 1000);
    puts("PASS");
    return 0;
}

int main(int argc, char **argv) {
    HANDLE threads[4];
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc == 3 && (!strcmp(argv[1], "build-host") || !strcmp(argv[1], "build-client")))
        return check_build(!strcmp(argv[1], "build-host"), atoi(argv[2]));
    players = argc > 1 ? atoi(argv[1]) : 4;
    ticks = argc > 2 ? (uint32_t)atoi(argv[2]) : 600;
    port = argc > 4 ? atoi(argv[4]) : 37840;
    CHECK(players >= 2 && players <= 4 && ticks >= 500);
    CHECK(np_crc64(0, "123456789", 9) == UINT64_C(0x6c40df5f0b497347));
    CHECK(np_interp_sample(1, 3, 2) == 0.5f);
    save_state_provider(&provider);
    uint32_t x = 1;
    for (size_t i = 0; i < sizeof extra; i++) {
        x = 1664525*x+1013904223;
        extra[i] = (uint8_t)(x>>24);
    }
    window(), packets(), parity();
    impaired = argc > 3 && atoi(argv[3]);
    channels();
    legacy_mode = argc > 5 && atoi(argv[5]);
    plant = legacy_mode ? 0 : ticks >= 2500 ? 2000 : 400;
    for (int i = 0; i < players; i++) {
        copies[i].id = i;
        threads[i] = CreateThread(NULL, 0, play, &copies[i], 0, NULL);
        CHECK(threads[i]);
    }
    for (int i = 0; i < 90; i++) {
        if (WaitForMultipleObjects((DWORD)players, threads, TRUE, 10000) == WAIT_OBJECT_0) break;
        printf("Progress %ld\n", progress);
        CHECK(i < 89);
    }
    for (int i = 0; i < players; i++) {
        Copy *c = &copies[i];
        CloseHandle(threads[i]);
        printf("P%d first=%u tick=%u hash=%016llx rollback=%u resync=%u loss=%u repair=%llu ms wake=%.1f us\n", i+1,
               c->first, c->tick, (unsigned long long)c->state, c->stats.rollbacks, c->stats.resyncs,
               c->summary.lost, c->repair, c->summary.wake_us);
        CHECK(c->state == copies[0].state && c->recorded == ticks && c->tick == ticks);
        CHECK(!impaired || c->summary.lost);
        CHECK(legacy_mode ? !c->stats.rollbacks : !i || c->stats.rollbacks);
    }
    CHECK(legacy_mode || players < 3 || copies[players-1].first > 1);
    CHECK(copies[1].repair < 1000);
    puts("PASS");
    return 0;
}
