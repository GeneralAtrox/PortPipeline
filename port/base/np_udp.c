/* np_udp.c: netplay's UDP transport (netplay.h NpTransport). One socket, one net_link per other copy: a joiner has one,
 * to the host; a host has one per player and a door, a listening link that answers callers. A caller the door lets in
 * (same version, same game: net_link's handshake) gets a link of its own, bound to its address, and the door listens
 * again. A worker thread keeps every link (packets in, retries, keep-alives, time-outs) while the game runs, draws or
 * waits, and hands each message to the session with the lock held. Reliable messages beyond a link's window wait in a
 * queue of their own (a late joiner's history). The planted bad network (loss, lag, jitter) is a test aid.
 *
 * Nearest existing: base/net_udp.c, now deleted (the same socket, worker and test network for one link; a process-wide single
 * instance). This one holds any number of links and any number of instances, so a test runs several copies at once. */
#include "np_udp_internal.h"
static void say(NpUdp *u, const char *fmt, ...)
{
    char b[300];
    va_list a;
    if (!u->log) return;
    va_start(a, fmt);
    vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    u->log(u->log_ctx, b);
}
static void lock(void *self) { AcquireSRWLockExclusive(&((NpUdp *)self)->lock); }
static void unlock(void *self) { ReleaseSRWLockExclusive(&((NpUdp *)self)->lock); }
static const char *state_name(NetState s)
{
    static const char *const n[] = {"idle", "listening", "connecting", "up", "closed", "timed out", "refused"};
    return (unsigned)s < sizeof n / sizeof n[0] ? n[s] : "?";
}
static int same(const struct sockaddr_in *a, const struct sockaddr_in *b) { return a->sin_addr.s_addr == b->sin_addr.s_addr && a->sin_port == b->sin_port; }

/* ---- links ---- */
static NetLink *new_link(NpUdp *u, NetCarrier c, void *ctx)
{
    NetLink *l = (NetLink *)malloc(sizeof *l);
    if (!l) { fprintf(stderr, "network: out of memory\n"); abort(); }
    net_link_init(l, c, ctx, u->digest, rnd(0));
    if (u->drop_ms) l->timeout_ms = u->drop_ms;
    return l;
}

static void queue_clear(UPeer *e)
{
    while (e->q_count) free(e->q[e->q_head]), e->q_head = (e->q_head + 1) % e->q_cap, e->q_count--;
    e->q_head = 0, e->held_len = 0;
}

static int send_(void *self, int peer, int reliable, const void *msg, int len)
{
    NpUdp *u = (NpUdp *)self;
    UPeer *e;
    Msg *m;
    if (peer < 0 || peer >= PEERS) return -1;
    e = &u->peer[peer];
    if (!e->link || net_link_state(e->link) != NET_ESTABLISHED || len <= 0 || len > NET_MAX_MSG) return -1;
    LARGE_INTEGER start;
    QueryPerformanceCounter(&start);
    InterlockedCompareExchange64(&u->signaled, start.QuadPart, 0);
    SetEvent(u->wake);
    if (!reliable) return net_link_send(e->link, 0, msg, len, now_ms(u));
    if (!e->q_count && net_link_send(e->link, 1, msg, len, now_ms(u)) == 0) return 0;
    if (e->q_count == QUEUE_MAX) {
        say(u, "network: player link %d stopped taking messages; it closes", peer);
        net_link_close(e->link);
        return -1;
    }
    if (e->q_count == e->q_cap) { /* the ring grows, kept in order */
        uint32_t n = e->q_cap ? e->q_cap * 2 : 64;
        Msg **q = (Msg **)malloc(n * sizeof *q);
        if (!q) return -1;
        for (uint32_t i = 0; i < e->q_count; i++) q[i] = e->q[(e->q_head + i) % e->q_cap];
        free(e->q), e->q = q, e->q_head = 0, e->q_cap = n;
    }
    m = (Msg *)malloc(sizeof *m);
    if (!m) return -1;
    m->len = (uint16_t)len;
    memcpy(m->data, msg, (size_t)len);
    e->q[(e->q_head + e->q_count++) % e->q_cap] = m;
    return 0;
}

static void flush(NpUdp *u, UPeer *e)
{
    while (e->q_count && net_link_send(e->link, 1, e->q[e->q_head]->data, e->q[e->q_head]->len, now_ms(u)) == 0)
        free(e->q[e->q_head]), e->q_head = (e->q_head + 1) % e->q_cap, e->q_count--;
}

static void drain(NpUdp *u, int i)
{
    UPeer *e = &u->peer[i];
    uint8_t b[NET_MAX_MSG];
    int rel, n;
    if (e->held_len) {
        if (!u->on_msg(u->ctx, i, e->held, e->held_len, e->held_rel)) return;
        e->held_len = 0;
    }
    while ((n = net_link_recv(e->link, &rel, b, sizeof b)) > 0) {
        SetEvent(u->heard);
        if (!u->on_msg(u->ctx, i, b, n, rel)) {
            memcpy(e->held, b, (size_t)n), e->held_len = n, e->held_rel = rel;
            return;
        }
    }
}

/* a link that changed state: the session hears of it; a host's closed link frees its place */
static void watch(NpUdp *u, int i)
{
    UPeer *e = &u->peer[i];
    NetState st = net_link_state(e->link), was = e->last;
    const NetStats *t = net_link_stats(e->link);
    if (st == was) return;
    say(u, "network: link %d %s -> %s (sent %u, got %u, resent %u, bad %u, round trip %u ms)", i, state_name(was), state_name(st), t->sent,
        t->received, t->retransmits, t->bad, t->rtt_ms);
    if (st == NET_REFUSED)
        say(u, "network: refused: the two copies differ (%s)", net_link_status(e->link) == NET_REFUSED_CONTENT ? "game data or build" : "network version");
    e->last = st;
    SetEvent(u->heard);
    u->on_peer(u->ctx, i, was, st);
    if (u->hosting && (st == NET_CLOSED || st == NET_TIMED_OUT || st == NET_REFUSED)) { /* the place is free for the next caller */
        e->bound = 0, e->closing = 0, e->last = NET_IDLE;
        queue_clear(e);
        net_link_init(e->link, peer_carrier, e, u->digest, rnd(0));
    }
}

/* the host: a packet from an address no link holds goes to the door; a caller it lets in takes a free place */
static void at_door(NpUdp *u, const struct sockaddr_in *from, const uint8_t *p, int n, uint32_t now)
{
    int i;
    u->door_route.to = *from;
    net_link_on_packet(u->door, p, n, now);
    if (net_link_state(u->door) != NET_ESTABLISHED) return;
    u->turned_away_before += u->door->stats.refused; /* the door's count goes with it */
    for (i = 0; i < PEERS && u->peer[i].bound; i++) {}
    if (i == PEERS) { /* no place at all: the caller is told goodbye */
        net_link_close(u->door);
    } else {
        UPeer *e = &u->peer[i];
        NetLink *l = e->link;
        e->link = u->door, e->link->carrier = peer_carrier, e->link->ctx = e;
        e->addr = *from, e->bound = 1, e->last = NET_LISTENING;
        u->door = l; /* the free place's idle link becomes the door */
    }
    net_link_init(u->door, door_carrier, &u->door_route, u->digest, rnd(0));
    if (u->drop_ms) u->door->timeout_ms = u->drop_ms;
    net_link_listen(u->door, now);
    if (i < PEERS) watch(u, i);
}

static DWORD WINAPI worker(void *arg)
{
    NpUdp *u = (NpUdp *)arg;
    uint8_t p[NET_MAX_PACKET + 64];
    while (!u->stop) {
        HANDLE events[] = {u->input, u->wake, np_discover_event(u->advert)};
        DWORD which = WaitForMultipleObjects(u->advert ? 3 : 2, events, FALSE, u->test ? 1 : 8);
        if (which == WAIT_OBJECT_0 + 1) {
            LARGE_INTEGER end;
            LONG64 start = InterlockedExchange64(&u->signaled, 0);
            QueryPerformanceCounter(&end);
            if (start) {
                InterlockedAdd64(&u->elapsed, end.QuadPart - start);
                InterlockedIncrement(&u->samples);
            }
        }
        WSANETWORKEVENTS ne;
        uint32_t now;
        if (which == WAIT_OBJECT_0) WSAEnumNetworkEvents(u->s, u->input, &ne);
        if (which == WAIT_OBJECT_0 + 2) np_discover_poll(u->advert, NULL, 0);
        lock(u);
        now = now_ms(u);
        if (u->nat) np_nat_tick(u, now);
        for (int batch = 0; batch < 256; batch++) {
            struct sockaddr_in from;
            int fl = sizeof from, n = recvfrom(u->s, (char *)p, sizeof p, 0, (struct sockaddr *)&from, &fl), i;
            if (n == SOCKET_ERROR) {
                if (WSAGetLastError() == WSAECONNRESET) continue; /* Windows reports a port that said no as an error here */
                break;
            }
            if (u->nat && np_nat_packet(u, &from, p, n)) continue;
            for (i = 0; i < PEERS && !(u->peer[i].bound && same(&u->peer[i].addr, &from)); i++) {}
            if (i < PEERS) {
                UPeer *e = &u->peer[i];
                net_link_on_packet(e->link, p, n, now);
                if (e->last != net_link_state(e->link)) watch(u, i);
                if (e->link->dgram_count || e->link->in[e->link->read_rel % NET_WINDOW].used) drain(u, i);
            }
            else if (u->hosting) at_door(u, &from, p, n, now);
        }
        for (int i = 0; i < PEERS; i++) {
            UPeer *e = &u->peer[i];
            if (!e->link) continue;
            net_link_tick(e->link, now);
        }
        test_tick(u, now, 0);
        for (int i = 0; i < PEERS; i++) {
            UPeer *e = &u->peer[i];
            if (!e->link) continue;
            if (net_link_state(e->link) == NET_ESTABLISHED) flush(u, e), drain(u, i);
            if (e->closing) {
                int busy = e->q_count != 0;
                for (int k = 0; k < NET_WINDOW && !busy; k++) busy = e->link->out[k].used;
                if (!busy || (int32_t)(now-e->closing) >= 0) net_link_close(e->link);
            }
            watch(u, i);
        }
        unlock(u);
    }
    return 0;
}

static void reconnect(void *self)
{
    NpUdp *u = (NpUdp *)self;
    UPeer *e = &u->peer[0];
    if (!u->joining) return;
    queue_clear(e);
    e->closing = 0;
    net_link_init(e->link, peer_carrier, e, u->digest, rnd(0));
    if (u->drop_ms) e->link->timeout_ms = u->drop_ms;
    net_link_connect(e->link, now_ms(u));
    e->last = NET_CONNECTING;
}

static NetState state(void *self, int peer)
{
    NpUdp *u = (NpUdp *)self;
    return peer >= 0 && peer < PEERS && u->peer[peer].link ? net_link_state(u->peer[peer].link) : NET_IDLE;
}
static const NetStats *stats(void *self, int peer)
{
    static const NetStats none = {0};
    NpUdp *u = (NpUdp *)self;
    return peer >= 0 && peer < PEERS && u->peer[peer].link ? net_link_stats(u->peer[peer].link) : &none;
}
static void close_peer(void *self, int peer)
{
    NpUdp *u = (NpUdp *)self;
    if (state(u, peer) == NET_ESTABLISHED) u->peer[peer].closing = (now_ms(u)+750u) | 1u;
}
static void wait_(void *self, uint32_t ms)
{
    NpUdp *u = (NpUdp *)self;
    if (u->heard) WaitForSingleObject(u->heard, ms);
    else Sleep(ms);
}
static uint32_t turned_away(void *self)
{
    NpUdp *u = (NpUdp *)self;
    return u->turned_away_before + (u->door ? u->door->stats.refused : 0);
}
static void blackout(void *self, uint32_t duration)
{
    NpUdp *u = self;
    u->blackout = now_ms(u) + duration;
    u->blacking_out = 1;
}
static uint32_t lost(void *self) { return ((NpUdp *)self)->lost; }

static void finish(void *self, uint32_t ms)
{
    NpUdp *u = (NpUdp *)self;
    uint32_t t0 = now_ms(u);
    for (;;) {
        int busy = 0, any = 0;
        lock(u);
        for (int i = 0; i < PEERS; i++) {
            UPeer *e = &u->peer[i];
            if (!e->link || net_link_state(e->link) != NET_ESTABLISHED) continue;
            any = 1;
            busy |= e->q_count != 0;
            for (int k = 0; k < NET_WINDOW && !busy; k++) busy = e->link->out[k].used;
        }
        if (!busy || now_ms(u) - t0 >= ms) {
            u->hosting = 0;
            if (any) say(u, "network: closing the links%s", busy ? " (some messages were not acknowledged)" : "");
            for (int i = 0; i < PEERS; i++)
                if (u->peer[i].link && net_link_state(u->peer[i].link) == NET_ESTABLISHED) net_link_close(u->peer[i].link);
            test_tick(u, 0, 1); /* the test network's held packets, the goodbyes too, go now */
            unlock(u);
            return;
        }
        unlock(u);
        Sleep(2);
    }
}

static void stop_(void *self)
{
    NpUdp *u = (NpUdp *)self;
    InterlockedExchange(&u->stop, 1);
    if (u->wake) SetEvent(u->wake);
    if (u->thread) WaitForSingleObject(u->thread, INFINITE), CloseHandle(u->thread);
    np_nat_close(u);
    np_discover_close(u->advert);
    if (u->wake) CloseHandle(u->wake);
    if (u->input) WSACloseEvent(u->input);
    if (u->s != INVALID_SOCKET) closesocket(u->s);
    if (u->wsa) WSACleanup();
    for (int i = 0; i < PEERS; i++) queue_clear(&u->peer[i]), free(u->peer[i].q), free(u->peer[i].link);
    free(u->door), free(u->test);
    if (u->heard) CloseHandle(u->heard);
    free(u);
}

static int open_(NpTransport *t, const char *join, int port, int hosting, const NpConfig *c, const uint8_t digest[NET_DIGEST],
                 NpOnMessage on_msg, NpOnPeer on_peer, void *ctx, void (*log)(void *, const char *), void *log_ctx)
{
    WSADATA w;
    struct sockaddr_in a;
    int buffer = 1 << 20;
    NpUdp *u = (NpUdp *)calloc(1, sizeof *u);
    if (!u) return -1;
    InitializeSRWLock(&u->lock);
    QueryPerformanceFrequency(&u->freq);
    u->s = INVALID_SOCKET, u->log = log, u->log_ctx = log_ctx, u->on_msg = on_msg, u->on_peer = on_peer, u->ctx = ctx;
    memcpy(u->digest, digest, NET_DIGEST);
    if (c) {
        u->drop_ms = c->drop_ms, u->loss = c->test_loss, u->lag = c->test_lag, u->jitter = c->test_jitter;
        if (u->loss || u->lag || u->jitter) u->test = (Held *)calloc(TEST_HELD, sizeof *u->test);
    }
    u->heard = CreateEventA(NULL, FALSE, FALSE, NULL);
    if (!u->heard || WSAStartup(MAKEWORD(2, 2), &w)) {
        say(u, "network: Winsock did not start");
        stop_(u);
        return -1;
    }
    u->wsa = 1;
    u->joining = join != NULL, u->hosting = hosting;
    u->s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = INADDR_ANY;
    a.sin_port = htons(join ? 0 : (u_short)port);
    if (u->s == INVALID_SOCKET || bind(u->s, (struct sockaddr *)&a, sizeof a)) {
        say(u, "network: can't open UDP port %d (in use?)", join ? 0 : port);
        stop_(u);
        return -1;
    }
    setsockopt(u->s, SOL_SOCKET, SO_RCVBUF, (const char *)&buffer, sizeof buffer);
    u->wake = CreateEventA(NULL, FALSE, FALSE, NULL);
    u->input = WSACreateEvent();
    if (!u->wake || !u->input || WSAEventSelect(u->s, u->input, FD_READ)) {
        stop_(u);
        return -1;
    }
    int code = np_nat_open(u, c, t);
    if (code < 0 || (join && !code && np_resolve(join, port, &u->join_addr))) { stop_(u); return -1; }
    if (hosting && c && c->advertise) u->advert = np_discover_open(port, 1);
    for (int i = 0; i < PEERS; i++) {
        UPeer *e = &u->peer[i];
        e->u = u, e->last = NET_IDLE;
        if (i == 0 || hosting) e->link = new_link(u, peer_carrier, e);
    }
    if (join) {
        UPeer *e = &u->peer[0];
        e->addr = u->join_addr, e->bound = 1;
        if (!code) {
            net_link_connect(e->link, now_ms(u));
            e->last = NET_CONNECTING;
        }
    } else {
        u->door_route.u = u;
        u->door = new_link(u, door_carrier, &u->door_route);
        net_link_listen(u->door, now_ms(u));
    }
    t->self = u, t->lock = lock, t->unlock = unlock, t->send = send_, t->close_peer = close_peer, t->reconnect = reconnect;
    t->state = state, t->stats = stats, t->wait = wait_, t->finish = finish, t->stop = stop_, t->turned_away = turned_away, t->lost = lost;
    t->blackout = blackout, t->wake_us = wake_us;
    u->thread = CreateThread(NULL, 0, worker, u, 0, NULL);
    if (!u->thread) { stop_(u); return -1; }
    say(u, "network: %s, UDP port %d", join ? "joining" : "hosting", join ? 0 : port);
    if (u->test) say(u, "network: TEST NETWORK: %d%% of packets lost, %d ms late, up to %d ms more", u->loss, u->lag, u->jitter);
    return 0;
}

int np_udp_transport(NpTransport *t, const NpConfig *c, const uint8_t digest[NET_DIGEST], NpOnMessage on_msg, NpOnPeer on_peer,
                     void *ctx, void (*log)(void *, const char *), void *log_ctx)
{
    return open_(t, c->join, c->port, c->join == NULL, c, digest, on_msg, on_peer, ctx, log, log_ctx);
}

static int knock_msg(void *ctx, int peer, const uint8_t *msg, int len, int reliable) { (void)ctx, (void)peer, (void)msg, (void)len, (void)reliable; return 1; }
static void knock_peer(void *ctx, int peer, NetState from, NetState to) { (void)ctx, (void)peer, (void)from, (void)to; }

int np_knock(NpTransport *t, const char *join, int port, const uint8_t game_digest[NET_DIGEST], void (*log)(void *, const char *), void *log_ctx)
{
    uint8_t dg[NET_DIGEST];
    np_digest(game_digest, dg);
    return open_(t, join, port, 0, NULL, dg, knock_msg, knock_peer, NULL, log, log_ctx);
}
