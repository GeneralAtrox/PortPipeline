#include "np_internal.h"
void say(NpSession *s, const char *fmt, ...)
{
    char b[400];
    va_list a;
    if (!s->g.log) return;
    va_start(a, fmt);
    vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    s->g.log(s->g.ctx, b);
}

void event(NpSession *s, NpEventKind k, int slot, int said, uint32_t tick)
{
    NpEvent e;
    e.kind = k, e.slot = slot, e.said = said, e.tick = tick;
    if (s->g.event) s->g.event(s->g.ctx, &e);
}

static void *grow(void *p, uint32_t have, uint32_t want, size_t each)
{
    uint8_t *q = (uint8_t *)realloc(p, (size_t)want * each);
    if (!q) { fprintf(stderr, "netplay: out of memory\n"); abort(); }
    memset(q + (size_t)have * each, 0, (size_t)(want - have) * each);
    return q;
}

static uint32_t room_for(uint32_t have, uint32_t i, uint32_t first)
{
    uint32_t n = have ? have : first;
    while (n <= i) n *= 2;
    return n;
}

/* the record of tick f, made when first asked for */
void rec(NpSession *s, uint32_t f)
{
    if (f < s->cap) return;
    {
        uint32_t n = room_for(s->cap, f, 1u << 14);
        s->flags = (uint8_t *)grow(s->flags, s->cap, n, 1);
        s->present = (uint8_t *)grow(s->present, s->cap, n, 1);
        s->got = (uint8_t *)grow(s->got, s->cap, n, 1);
        s->inp = (uint8_t *)grow(s->inp, s->cap, n, (size_t)s->players * (size_t)s->isz);
        s->cap = n;
    }
}
uint8_t *in_of(NpSession *s, uint32_t f, int slot) { rec(s, f); return s->inp + ((size_t)f * (size_t)s->players + (size_t)slot) * (size_t)s->isz; }

uint8_t *own_at(NpSession *s, uint32_t f)
{
    if (f >= s->ocap) {
        uint32_t n = room_for(s->ocap, f, 1u << 14);
        s->own = (uint8_t *)grow(s->own, s->ocap, n, (size_t)s->isz);
        s->ocap = n;
    }
    return s->own + (size_t)f * (size_t)s->isz;
}

static void mine_at(NpSession *s, uint32_t i)
{
    if (i < s->mcap) return;
    {
        uint32_t n = room_for(s->mcap, i, 1024u);
        s->mine = (uint64_t *)grow(s->mine, s->mcap, n, sizeof *s->mine);
        s->mhave = (uint8_t *)grow(s->mhave, s->mcap, n, 1);
        s->mcap = n;
    }
}

static void theirs_at(Peer *p, uint32_t i)
{
    if (i < p->hcap) return;
    {
        uint32_t n = room_for(p->hcap, i, 1024u);
        p->theirs = (uint64_t *)grow(p->theirs, p->hcap, n, sizeof *p->theirs);
        p->thave = (uint8_t *)grow(p->thave, p->hcap, n, 1);
        p->hcap = n;
    }
}

/* ---- sending ---- */
void send_msg(NpSession *s, int peer, int reliable, const void *m, int len) { s->t.send(s->t.self, peer, reliable, m, len); }

/* a message of the in-order stream: the sure copy on the reliable channel, the fast one (repeating the last few) unreliable */
static void stream_send(NpSession *s, int peer, NetInputs *out, const uint8_t *msg, int len, int fast)
{
    uint8_t f[NET_MAX_MSG], r[NET_MAX_MSG];
    int fl = 0, rl = 0;
    if (net_inputs_pack(out, msg, len, f + 5, NET_MAX_MSG - 5, &fl, r + 5, NET_MAX_MSG - 5, &rl)) return;
    w32(r+1, s->peer[peer].in.next_recv), w32(f+1, s->peer[peer].in.next_recv);
    r[0] = M_SURE;
    send_msg(s, peer, 1, r, rl + 5);
    if (fast && fl) f[0] = M_FAST, send_msg(s, peer, 0, f, fl + 5);
}

static void desync_found(NpSession *s, uint32_t tick, uint64_t a, uint64_t b, int theirs)
{
    if (s->desync) return;
    s->desync = tick ? tick : 1, s->desync_a = a, s->desync_b = b, s->desync_theirs = theirs;
}

static void hash_check(NpSession *s, int pi, uint32_t i)
{
    Peer *p = &s->peer[pi];
    if (i >= s->mcap || i >= p->hcap || !s->mhave[i] || !p->thave[i]) return;
    if (s->portable) {
        uint32_t f = i * (uint32_t)s->every;
        if (!s->host || p->repairing || f < p->repaired) return;
        if (s->mine[i] != p->theirs[i]) {
            if (!p->repair) p->repair = f;
        } else {
            uint8_t ok[6] = {M_CHECK_OK};
            w32(ok+1, f);
            send_msg(s, pi, 1, ok, sizeof ok);
            s->matched++;
        }
    } else if (s->mine[i] == p->theirs[i]) s->matched++;
    else desync_found(s, i * (uint32_t)s->every, s->mine[i], p->theirs[i], 0);
}

static void send_hashes(NpSession *s, int peer, uint32_t first, uint32_t last)
{
    uint8_t m[6 + BATCH_H * 8];
    while (first <= last) {
        uint32_t n = last - first + 1u;
        if (n > BATCH_H) n = BATCH_H;
        m[0] = M_HASH, w32(m + 1, first), m[5] = (uint8_t)n;
        for (uint32_t i = 0; i < n; i++) mine_at(s, first + i), w64(m + 6 + 8 * i, s->mine[first + i]);
        send_msg(s, peer, 1, m, 6 + 8 * (int)n);
        first += n;
    }
}

/* host: every decided record a peer has not had yet */
static void send_records(NpSession *s, int pi)
{
    Peer *p = &s->peer[pi];
    int each = 1 + s->players * s->isz, batch = (NET_INPUT_MSG - 5) / each;
    uint8_t m[NET_INPUT_MSG];
    if (batch > BATCH_R) batch = BATCH_R;
    while (p->r_sent && p->r_sent <= s->last_final) {
        uint32_t first = p->r_sent, n = s->last_final - first + 1u;
        if (n > (uint32_t)batch) n = (uint32_t)batch;
        w32(m, first), m[4] = (uint8_t)n;
        for (uint32_t i = 0; i < n; i++) {
            uint8_t *o = m + 5 + (size_t)each * i;
            o[0] = s->present[first + i];
            memcpy(o + 1, in_of(s, first + i, 0), (size_t)s->players * (size_t)s->isz);
        }
        p->r_sent += n;
        stream_send(s, pi, &p->out, m, 5 + each * (int)n, !p->repairing && p->r_sent > s->last_final);
    }
}

/* joiner: its inputs up to upto */
void send_inputs(NpSession *s, uint32_t upto)
{
    int batch = (NET_INPUT_MSG - 5) / s->isz;
    uint8_t m[NET_INPUT_MSG];
    if (batch > BATCH_J) batch = BATCH_J;
    while (s->j_sent <= upto) {
        uint32_t first = s->j_sent, n = upto - first + 1u;
        if (n > (uint32_t)batch) n = (uint32_t)batch;
        w32(m, first), m[4] = (uint8_t)n;
        for (uint32_t i = 0; i < n; i++) memcpy(m + 5 + (size_t)s->isz * i, own_at(s, first + i), (size_t)s->isz);
        s->j_sent += n;
        stream_send(s, 0, &s->peer[0].out, m, 5 + s->isz * (int)n, s->j_sent > upto);
    }
}

static void send_setup(NpSession *s, int pi)
{
    Peer *p = &s->peer[pi];
    uint8_t m[NET_MAX_MSG];
    uint32_t epoch = p->epoch;
    m[0] = M_WELCOME, m[1] = NP_VERSION, m[2] = (uint8_t)p->slot, m[3] = (uint8_t)s->players, m[4] = (uint8_t)s->isz,
    m[5] = (uint8_t)s->delay, w32(m + 6, (uint32_t)s->every), w32(m + 10, s->last_final), w32(m + 14, s->setup_len);
    memcpy(m + 18, s->identity, sizeof s->identity);
    send_msg(s, pi, 1, m, 18 + sizeof s->identity);
    for (uint32_t o = 0; o < s->setup_len; o += PIECE) {
        uint32_t n = s->setup_len - o < PIECE ? s->setup_len - o : PIECE;
        m[0] = M_SETUP;
        memcpy(m + 1, s->setup + o, n);
        send_msg(s, pi, 1, m, (int)n + 1);
    }
    if (s->portable && !np_state_send(s, pi, s->last_final + 1)) {
        if (p->epoch != epoch) return;
        char failure[] = " Snapshot provider unavailable. Retry at a safe point.";
        failure[0] = M_REFUSE;
        send_msg(s, pi, 1, failure, sizeof failure);
        np_disconnect(s, pi);
        return;
    }
    m[0] = M_SETUP_END;
    send_msg(s, pi, 1, m, 1);
    if (!s->portable && s->h_last) send_hashes(s, pi, 1, s->h_last);
    if (s->channels) p->dirty = UINT32_MAX;
    p->r_sent = s->portable || s->channels ? s->last_final + 1 : 1, p->setup_sent = 1;
    say(s, "netplay: player %d connected at tick %u", p->slot + 1, p->r_sent);
    event(s, NP_EV_CONNECTED, p->slot, 0, s->last_final);
}

/* host, lock held: a new player gets the setup, the hashes and every record so far; then each new record */
void service(NpSession *s)
{
    for (int i = 0; i < MAX_PEERS; i++) {
        Peer *p = &s->peer[i];
        if (!p->up || !p->slot || p->leaving) continue;
        if (!s->setup_set) np_tell_seats(s, i);
        if (!p->setup_sent && s->setup_set && s->simulated == s->last_final) send_setup(s, i);
        if (!s->channels && p->setup_sent) send_records(s, i);
    }
}

/* ---- what comes in (the transport's worker, lock held) ---- */
static void take_stream(NpSession *s, int pi)
{
    Peer *p = &s->peer[pi];
    uint8_t m[NET_INPUT_MSG];
    int n, each = s->host ? s->isz : 1 + s->players * s->isz;
    while ((n = net_inputs_next(&p->in, m, sizeof m)) > 0) {
        uint32_t first = n >= 5 ? r32(m) : 0u, k = n >= 5 ? m[4] : 0u;
        if (!first || first > (1u << 26) || n < 5 + (int)k * each) continue;
        for (uint32_t i = 0; i < k; i++) {
            uint32_t f = first + i;
            const uint8_t *o = m + 5 + (size_t)each * i;
            if (s->host) {
                if (f > s->last_final && f - s->last_final <= 128 && p->slot) memcpy(in_of(s, f, p->slot), o, (size_t)s->isz), s->got[f] |= (uint8_t)(1u << p->slot);
            } else {
                rec(s, f);
                if (f > s->newest) s->newest = f;
                s->flags[f] = R_HAVE, s->present[f] = o[0];
                memcpy(in_of(s, f, 0), o + 1, (size_t)s->players * (size_t)s->isz);
            }
        }
    }
}

static void on_setup(NpSession *s, const uint8_t *m, int len)
{
    if (s->setup_end || s->refused) return;
    if (m[0] == M_WELCOME && len >= 18) {
        if (!np_identical(s, 0, m + 18, len - 18)) return;
        if (!m[2] || m[2] >= s->players || m[5] > 30 || r32(m+10) >= (1u << 26) ||
            m[1] != NP_VERSION || m[3] != s->players || m[4] != s->isz) {
            say(s, "netplay: the host's game has %d seats and %d-byte inputs, this one %d and %d: refused", m[3], m[4], s->players, s->isz);
            s->refused = 1;
            return;
        }
        s->slot = m[2], s->delay = m[5], s->every = (int)r32(m + 6), s->host_ticks = r32(m + 10), s->setup_len = r32(m + 14);
        s->last_final = s->host_ticks, s->setup_got = 0, s->welcomed = 1;
        free(s->setup);
        s->setup = s->setup_len && s->setup_len < (1u << 24) ? (uint8_t *)malloc(s->setup_len) : NULL;
        if (!s->setup && s->setup_len) s->refused = 1;
    } else if (m[0] == M_SETUP && s->welcomed && s->setup && s->setup_got + (uint32_t)(len - 1) <= s->setup_len) {
        memcpy(s->setup + s->setup_got, m + 1, (size_t)len - 1), s->setup_got += (uint32_t)(len - 1);
    } else if (m[0] == M_SETUP_END && s->welcomed) {
        if (s->setup_got == s->setup_len) s->setup_end = 1;
        else s->refused = 1;
    }
}

static int free_seat(NpSession *s);

int on_msg(void *ctx, int pi, const uint8_t *m, int len, int reliable)
{
    NpSession *s = (NpSession *)ctx;
    Peer *p;
    if (pi < 0 || pi >= MAX_PEERS || len < 1) return 1;
    p = &s->peer[pi];
    if (!p->up || p->leaving || (s->host && !p->slot && m[0] != M_IDENT)) return 1;
    if (!reliable && m[0] != M_FAST && m[0] != M_CHANNEL) return 1;
    switch (m[0]) {
    case M_IDENT:
        if (!s->host || p->slot) break;
        if (!np_identical(s, pi, m, len)) { np_disconnect(s, pi); break; }
        p->slot = free_seat(s);
        if (!p->slot) {
            uint8_t full = M_FULL;
            say(s, "netplay: a caller was turned away: all %d seats are taken", s->players);
            send_msg(s, pi, 1, &full, 1);
            np_disconnect(s, pi);
            event(s, NP_EV_TURNED_AWAY, 0, 1, s->last_final);
            return 1;
        }
        s->seat[p->slot] = pi, s->j0[p->slot] = 0;
        for (uint32_t f = s->last_final + 1u; f < s->cap; f++) s->got[f] &= (uint8_t)~(1u << p->slot);
        break;
    case M_REFUSE:
        if (!s->host && len > 1) {
            snprintf(s->diagnostic, sizeof s->diagnostic, "%.*s", len-1, (const char *)m+1);
            say(s, "netplay: %s", s->diagnostic);
            s->refused = 1;
        }
        break;
    case M_RESYNC_STATE:
        if (!s->host && s->portable && s->welcomed) np_state_recv(s, m, len);
        break;
    case M_CHECK: case M_CHECK_OK: case M_PREPARE: case M_LOADED: case M_COMMIT:
        np_gate_recv(s, pi, m, len);
        break;
    case M_CHANNEL: case M_BUCKET: case M_BASELINE:
        return np_channel_recv(s, pi, m, len, reliable);
    case M_FAST:
    case M_SURE:
        if (len < 6) break;
        if (r32(m+1) > p->out.acked && r32(m+1) <= p->out.next_send) p->out.acked = r32(m+1);
        m += 4, len -= 4;
        if (reliable && !net_inputs_fits(&p->in, m + 1, len - 1)) return 0;
        net_inputs_on_packet(&p->in, m + 1, len - 1);
        take_stream(s, pi);
        break;
    case M_HASH:
        if ((!s->portable || s->host) && s->every > 0 && len >= 6 && len >= 6 + 8 * m[5] && r32(m + 1) < (1u << 22))
            for (uint32_t i = 0, at = r32(m + 1); i < m[5]; i++) {
                theirs_at(p, at + i);
                p->theirs[at + i] = r64(m + 6 + 8 * i), p->thave[at + i] = 1;
                hash_check(s, pi, at + i);
            }
        break;
    case M_READY:
        if (s->host && len >= 5) p->ready_from = r32(m + 1);
        break;
    case M_DESYNC:
        if (!s->portable && len >= 5 && !s->desync) s->desync = r32(m + 1), s->desync_theirs = 1;
        break;
    case M_LEAVE:
        if (s->host) np_disconnect(s, pi);
        else s->host_left = 1;
        break;
    case M_FULL:
        if (!s->host) s->full = 1;
        break;
    case M_SEATS:
        if (!s->host && !s->welcomed && len == 3 && m[1] && m[1] < s->players) s->slot = m[1], s->seats = m[2];
        break;
    default:
        if (!s->host) on_setup(s, m, len);
    }
    return 1;
}

static int free_seat(NpSession *s)
{
    for (int k = 1; k < s->players; k++)
        if (s->seat[k] < 0) return k;
    return 0;
}

void link_stats_add(NetStats *to, const NetStats *t)
{
    to->sent += t->sent, to->received += t->received, to->retransmits += t->retransmits, to->duplicates += t->duplicates;
    to->bad += t->bad, to->dropped_dgrams += t->dropped_dgrams, to->refused += t->refused;
    if (t->jitter_ms > to->jitter_ms) to->jitter_ms = t->jitter_ms;
    if (t->rtt_ms > to->rtt_ms) to->rtt_ms = t->rtt_ms;
}

void on_peer(void *ctx, int pi, NetState from, NetState to)
{
    NpSession *s = (NpSession *)ctx;
    Peer *p;
    if (pi < 0 || pi >= MAX_PEERS) return;
    p = &s->peer[pi];
    if (to == NET_ESTABLISHED) {
        p->up = 1, p->setup_sent = 0, p->seats_told = 0, p->leaving = 0, p->lost = 0, p->r_sent = 0, p->ready_from = 0;
        net_inputs_init(&p->out), net_inputs_init(&p->in);
        if (p->thave) memset(p->thave, 0, p->hcap);
        p->loaded = p->dirty = p->repair = p->repairing = p->repaired = 0;
        p->deadline = 0, p->connected = now_ms();
        p->epoch++;
        np_channels_reset(s, pi);
        if (p->slot) s->seat[p->slot] = -1, s->j0[p->slot] = 0, p->slot = 0;
        if (!s->host) s->seats = 0, send_msg(s, 0, 1, s->identity, sizeof s->identity);
    } else if (from == NET_ESTABLISHED) {
        link_stats_add(&s->gone, s->t.stats(s->t.self, pi));
        p->up = 0;
        if (!p->leaving && s->t.close_peer) s->t.close_peer(s->t.self, pi);
        if (s->host) p->lost = 1; /* its seat empties at the next tick */
        else s->host_lost = 1;
    }
}

/* lock held: this copy's hash of tick f; it goes to the other side, and is checked */
void hash_put(NpSession *s, uint32_t f, uint64_t h)
{
    uint32_t i = f / (uint32_t)s->every;
    mine_at(s, i);
    s->mine[i] = h, s->mhave[i] = 1, s->h_last = i;
    for (int pi = 0; pi < MAX_PEERS; pi++) {
        Peer *p = &s->peer[pi];
        if (!p->up || (s->host && !p->setup_sent)) continue;
        if (!s->portable || !s->host) send_hashes(s, pi, i, i);
        hash_check(s, pi, i);
    }
}
