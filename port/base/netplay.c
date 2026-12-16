/* The frame thread owns guest execution. The transport worker only queues data. */
#include "np_internal.h"

/* Even if both peers block before the next bundle, keep repeating their
 * outstanding inputs. Reuse the fast datagram format and the original
 * sequence numbers so the receiver still delivers each record only once. */
static void repeat_inputs(NpSession *s, int pi)
{
    Peer *p = &s->peer[pi];
    const NetInputs *out = &p->out;
    if (!p->up || p->leaving || p->repairing || out->acked >= out->next_send || out->next_send - out->acked > NET_INPUT_HELD) return;
    uint8_t fast[NET_MAX_MSG] = {M_FAST};
    int at = 10;
    w32(fast+1, p->in.next_recv);
    /* net_inputs uses big-endian sequences and lengths inside the envelope. */
    for (uint32_t id = out->acked; id < out->next_send && fast[9] < NET_INPUT_REPEAT + 1; id++) {
        const NetInputMsg *msg = &out->sent[id % NET_INPUT_HELD];
        if (at + 6 + msg->len > NET_MAX_MSG) break;
        for (int i = 0; i < 4; i++) fast[5+i] = fast[at+i] = (uint8_t)(id >> (24-8*i));
        fast[at+4] = (uint8_t)(msg->len >> 8), fast[at+5] = (uint8_t)msg->len;
        memcpy(fast+at+6, msg->data, msg->len);
        at += 6 + msg->len;
        fast[9]++;
    }
    send_msg(s, pi, 0, fast, at);
}

/* host, lock held, at each tick's start: players who left or were lost, a caller turned away */
void host_watch(NpSession *s, uint32_t f)
{
    uint32_t r = s->t.turned_away(s->t.self);
    if (r > s->refused_seen) say(s, "netplay: %s %u: a caller with another version of the game was turned away", s->word, f), event(s, NP_EV_TURNED_AWAY, 0, 0, f);
    s->refused_seen = r;
    for (int i = 0; i < MAX_PEERS; i++) {
        Peer *p = &s->peer[i];
        int k = p->slot;
        if (p->up && ((!k && now_ms()-p->connected >= s->timeout) ||
            (p->deadline && (int32_t)(now_ms()-p->deadline) >= 0))) np_disconnect(s, i);
        if (!k || (!p->lost && !p->leaving)) continue;
        if (s->j0[k] || p->ready_from) say(s, "netplay: player %d %s at %s %u; seat %d is empty from here", k + 1, p->leaving ? "said goodbye" : "left", s->word, f, k + 1);
        if (s->j0[k] || p->ready_from || p->setup_sent) event(s, NP_EV_LEFT, k, p->leaving, f);
        s->j0[k] = 0, p->ready_from = 0, s->seat[k] = -1, p->slot = 0;
        p->lost = 0;
    }
}

void np_service(NpSession *s)
{
    if (!s || s->end) return;
    L(s);
    if (s->host) { host_watch(s, s->last_final+1); service(s); }
    np_publish(s);
    U(s);
}

static int enough(NpSession *s, uint32_t f, NpWaitFor what, int k)
{
    if (s->desync) return 1;
    if (!s->host) return s->host_left || s->host_lost || (s->flags[f] & R_HAVE);
    if (what == NP_WAIT_FIRST) {
        for (int i = 0; i < MAX_PEERS; i++)
            if (s->peer[i].up && s->peer[i].slot && s->peer[i].ready_from) return 1;
        return 0;
    }
    int pi = s->seat[k];
    return pi < 0 || !s->peer[pi].up || s->peer[pi].leaving || (s->got[f] >> k & 1);
}

/* lock held on entry and exit: until the tick can go on */
static void wait_for(NpSession *s, uint32_t f, NpWaitFor what, int k)
{
    static const char *const names[] = {"a player to join", "a player's input", "the host's inputs"};
    uint32_t t0 = now_ms(), w, retry = 8;
    int told = 0;
    while (!enough(s, f, what, k)) {
        w = now_ms() - t0;
        if (what != NP_WAIT_FIRST && w >= retry && w < s->timeout) {
            repeat_inputs(s, s->host ? s->seat[k] : 0);
            retry = w + (w < 16 ? 10u : w < 50 ? 32u : 125u);
        }
        if (s->host) { host_watch(s, f); service(s); }
        if (what != NP_WAIT_FIRST && w >= s->timeout) {
            int pi = s->host ? s->seat[k] : 0;
            if (!s->host) s->host_lost = 1;
            if (pi >= 0) np_disconnect(s, pi);
            break;
        }
        U(s);
        if (s->g.idle) s->g.idle(s->g.ctx, what, now_ms() - t0);
        else s->t.wait(s->t.self, 2);
        L(s);
        if (!told && now_ms() - t0 > 1000) told = 1, say(s, "netplay: %s %u: waiting for %s", s->word, f, names[what]);
    }
    w = now_ms() - t0;
    s->waits++, s->wait_ms += w, s->waited_us += (uint64_t)w * 1000u;
    if (w > s->wait_max) s->wait_max = w;
}

static void host_tick(NpSession *s, uint32_t f, const void *input)
{
    uint8_t pres = 1;
    if (s->portable) np_repair(s, f);
    while (s->own_next < f + (uint32_t)s->delay) memset(in_of(s, s->own_next++, 0), 0, (size_t)s->isz); /* before any input was taken */
    memcpy(in_of(s, f + (uint32_t)s->delay, 0), input, (size_t)s->isz), s->own_next = f + (uint32_t)s->delay + 1u;
    service(s);
    if (f == 1 && s->wait_first) wait_for(s, f, NP_WAIT_FIRST, 0);
    for (int i = 0; i < MAX_PEERS; i++) {
        Peer *p = &s->peer[i];
        if (p->up && p->slot && p->ready_from) {
            s->j0[p->slot] = p->ready_from > f ? p->ready_from : f, p->ready_from = 0;
            say(s, "netplay: player %d is in from %s %u, delay %d %ss", p->slot + 1, s->word, s->j0[p->slot], s->delay, s->word);
            event(s, NP_EV_IN, p->slot, 0, s->j0[p->slot]);
        }
    }
    for (int k = 1; k < s->players; k++) {
        if (!s->j0[k] || f < s->j0[k]) {
            memset(in_of(s, f, k), 0, (size_t)s->isz);
            continue;
        }
        if (!(s->got[f] >> k & 1)) wait_for(s, f, NP_WAIT_PLAYER, k);
        if (s->got[f] >> k & 1) pres = (uint8_t)(pres | 1u << k);
        else {
            say(s, "netplay: %s %u: player %d is gone; seat %d is empty from here", s->word, f, k + 1, k + 1);
            s->j0[k] = 0;
            memset(in_of(s, f, k), 0, (size_t)s->isz);
        }
    }
    s->present[f] = pres, s->flags[f] = R_HAVE, s->last_final = f;
    service(s);
}

static void join_tick(NpSession *s, uint32_t f, const void *input)
{
    rec(s, f);
    if (!s->ready && f > s->host_ticks && f > s->newest && !(s->flags[f] & R_HAVE)) {
        uint8_t m[5];
        s->ready = 1, s->j_sent = f;
        for (uint32_t g = f; g < f + (uint32_t)s->delay; g++) memset(own_at(s, g), 0, (size_t)s->isz);
        m[0] = M_READY, w32(m + 1, f);
        send_msg(s, 0, 1, m, 5);
        say(s, "netplay: caught up with the host at %s %u: playing live as player %d", s->word, f, s->slot + 1);
        event(s, NP_EV_CAUGHT_UP, s->slot, 0, f);
    }
    if (s->ready) {
        memcpy(own_at(s, f + (uint32_t)s->delay), input, (size_t)s->isz);
        send_inputs(s, f + (uint32_t)s->delay);
    }
}

static int stop_desync(NpSession *s)
{
    if (!s->desync_theirs) {
        uint8_t m[5];
        m[0] = M_DESYNC, w32(m + 1, s->desync);
        for (int pi = 0; pi < MAX_PEERS; pi++)
            if (s->peer[pi].up) send_msg(s, pi, 1, m, 5);
        say(s, "netplay: DESYNC at %s %u: this copy's hash %016llx, the other's %016llx: the copies went out of step", s->word, s->desync,
            (unsigned long long)s->desync_a, (unsigned long long)s->desync_b);
    } else say(s, "netplay: DESYNC at %s %u, found by another copy: the copies went out of step", s->word, s->desync);
    s->end = NP_END_DESYNC;
    return NP_STOP;
}

int np_tick(NpSession *s, uint32_t f, const void *input, NpTick *out)
{
    int r = NP_GO;
    int check = s->every > 0 && f % (uint32_t)s->every == 0 && s->g.hash;
    if (s->end || !f || f != s->simulated + 1) return NP_STOP;
    L(s);
    if (s->host) { host_watch(s, f); host_tick(s, f, input); }
    else {
        join_tick(s, f, input);
        U(s);
        if (np_advance(s, 0, s->timeout) != NP_GO) return NP_STOP;
        L(s);
        if (!s->host_left && !s->host_lost && !s->desync && np_predict(s, f, out)) {
            s->simulated = f;
            np_publish(s);
            U(s);
            return NP_GO;
        }
        U(s);
        if (np_confirm(s) != NP_GO) return NP_STOP;
        L(s);
        if (!(s->flags[f] & R_HAVE)) wait_for(s, f, NP_WAIT_HOST, 0);
        if (s->checked) {
            U(s);
            if (np_confirm(s) != NP_GO) return NP_STOP;
            L(s);
        }
    }
    if (s->desync) r = stop_desync(s);
    else if (!s->host && !(s->flags[f] & R_HAVE)) {
        s->end = s->host_left ? NP_END_HOST_LEFT : NP_END_HOST_LOST;
        say(s, "netplay: %s %u: the host %s", s->word, f, s->host_left ? "left the game" : "is gone");
        r = NP_STOP;
    }
    if (r == NP_GO) {
        out->tick = f, out->present = s->present[f];
        memcpy(out->input, in_of(s, f, 0), (size_t)s->players * (size_t)s->isz);
        if (!check) np_publish(s);
    }
    U(s);
    if (r == NP_GO && check) {
        uint64_t h = s->g.hash(s->g.ctx, f);
        L(s);
        if (s->portable) r = np_check(s, f, h);
        else hash_put(s, f, h);
        np_publish(s);
        if (s->desync) r = stop_desync(s);
        U(s);
    }
    if (r == NP_GO) { s->simulated = f; np_record(s, out); }
    return r;
}

/* ---- set up and end ---- */
void np_digest(const uint8_t game[NET_DIGEST], uint8_t out[NET_DIGEST])
{
    static const char tag[] = "phangrade netplay v2 async";
    uint32_t x = 0x9e3779b9u ^ NP_VERSION;
    for (size_t i = 0; i < sizeof tag; i++) x = (x ^ (uint8_t)tag[i]) * 16777619u;
    for (int i = 0; i < NET_DIGEST; i++) {
        x ^= x << 13, x ^= x >> 17, x ^= x << 5;
        out[i] = (uint8_t)(game[i] ^ x);
    }
}

static void log_thunk(void *ctx, const char *line)
{
    NpGame *g = &((NpSession *)ctx)->g;
    if (g->log) g->log(g->ctx, line);
}
NpSession *np_start(const NpGame *game, const NpConfig *cfg)
{
    uint8_t dg[NET_DIGEST];
    if (game->players < 2 || game->players > NP_MAX_PLAYERS || game->input_size < 1 || game->input_size > NP_MAX_INPUT) return NULL;
    NpSession *s = (NpSession *)calloc(1, sizeof *s);
    if (!s) return NULL;
    s->g = *game, s->host = cfg->join == NULL, s->players = game->players, s->isz = game->input_size;
    s->delay = cfg->delay >= 0 && cfg->delay <= 30 ? cfg->delay : 3, s->every = cfg->hash_every > 0 ? cfg->hash_every : 0;
    s->wait_first = cfg->wait_first, s->own_next = 1, s->word = game->tick_word && *game->tick_word ? game->tick_word : "tick";
    for (int k = 0; k < NP_MAX_PLAYERS; k++) s->seat[k] = -1;
    for (int i = 0; i < MAX_PEERS; i++) net_inputs_init(&s->peer[i].out), net_inputs_init(&s->peer[i].in);
    s->first = 1, s->timeout = cfg->drop_ms ? cfg->drop_ms : NET_TIMEOUT_MS;
    np_setup_ops(s, cfg->pred_max);
    np_identity(s, cfg);
    if (!np_channels_init(s)) { free(s); return NULL; }
    rec(s, 1);
    np_digest(cfg->digest, dg);
    if ((cfg->open ? cfg->open : np_udp_transport)(&s->t, cfg, dg, on_msg, on_peer, s, log_thunk, s)) {
        np_channels_free(s);
        free(s->flags), free(s->present), free(s->got), free(s->inp), free(s);
        return NULL;
    }
    L(s), np_publish(s), U(s);
    np_mark_live(s);
    s->join_start = now_ms();
    return s;
}

int np_is_host(const NpSession *s) { return s->host; }
int np_slot(const NpSession *s) { return s->host ? 0 : s->slot; }
int np_delay(const NpSession *s) { return s->delay; }
int np_hash_every(const NpSession *s) { return s->every; }
uint32_t np_host_ticks(const NpSession *s) { return s->host_ticks; }
int np_catching_up(const NpSession *s) { return !s->host && !s->ready; }
NpEnd np_end(const NpSession *s) { return s->end; }
uint64_t np_waited_us(const NpSession *s) { return s->waited_us; }

void np_set_setup(NpSession *s, const void *blob, uint32_t len)
{
    L(s);
    free(s->setup);
    s->setup = len ? (uint8_t *)malloc(len) : NULL;
    s->setup_len = s->setup ? len : 0;
    if (s->setup) memcpy(s->setup, blob, len);
    s->setup_set = 1, s->setup_got = s->setup_len; /* np_setup gives the host its own blob too */
    U(s);
}

const uint8_t *np_setup(const NpSession *s, uint32_t *len)
{
    *len = s->setup_got == s->setup_len ? s->setup_len : 0;
    return *len ? s->setup : NULL;
}

int np_join(NpSession *s, uint32_t give_up_ms)
{
    int r = NP_WAIT;
    uint32_t t = now_ms() - s->join_start;
    if (s->host) return NP_GO;
    L(s);
    NetState st = s->t.state(s->t.self, 0);
    if (s->refused || st == NET_REFUSED) s->end = NP_END_REFUSED, r = NP_STOP;
    else if (s->setup_end) {
        if (s->portable && !s->joined) {
            s->first = s->host_ticks + 1;
            say(s, "netplay: join snapshot tick %u, %u raw, %u wire bytes (%s), setup in %u ms",
                s->first, s->state_raw, s->state_len, s->state_len == s->state_raw ? "raw" : "XPRESS Huffman", t);
            if (!np_state_load(s, s->first)) { U(s); return NP_STOP; }
            s->confirmed = s->simulated = s->host_ticks;
        }
        if (s->channels) s->first = s->host_ticks+1;
        s->joined = 1, r = NP_GO;
    } else if (s->full) s->end = NP_END_FULL, r = NP_STOP;
    else if (s->host_left) s->end = NP_END_HOST_LEFT, r = NP_STOP; /* it said goodbye: don't reconnect */
    else if (t >= give_up_ms) s->end = NP_END_NO_HOST, r = NP_STOP;
    else if (st == NET_TIMED_OUT || st == NET_CLOSED) {
        free(s->state), s->state = NULL;
        s->state_got = s->state_tick = s->checked = s->newest = 0;
        s->host_lost = s->host_left = s->welcomed = s->setup_end = 0;
        memset(s->flags, 0, s->cap);
        s->t.reconnect(s->t.self);
    }
    if (r == NP_GO) np_publish(s);
    if (r == NP_STOP) np_disconnect(s, 0);
    if (!s->said_hello && t > 2000 && r == NP_WAIT) s->said_hello = 1, say(s, "netplay: waiting for the host");
    U(s);
    if (r == NP_WAIT) s->t.wait(s->t.self, 2);
    return r;
}

void np_test_blackout(NpSession *s, uint32_t ms)
{
    if (s->t.blackout) { L(s); s->t.blackout(s->t.self, ms); U(s); }
}

void np_wait(NpSession *s, uint32_t ms) { s->t.wait(s->t.self, ms); }
void np_finish(NpSession *s, uint32_t ms) { s->t.finish(s->t.self, ms); }

const char *np_end_text(NpEnd e)
{
    static const char *const n[] = {"", "the copies went out of step", "the host left the game", "the host is gone",
                                    "the host runs another version of the game", "every seat is taken", "no host answered", "snapshot unavailable or invalid", "load barrier failed or timed out"};
    return (unsigned)e < sizeof n / sizeof n[0] ? n[e] : "?";
}

uint32_t np_desync(const NpSession *s, uint64_t *mine, uint64_t *theirs, int *found_by_other)
{
    if (mine) *mine = s->desync_a;
    if (theirs) *theirs = s->desync_b;
    if (found_by_other) *found_by_other = (int)s->desync_theirs;
    return s->desync;
}

void np_leave(NpSession *s, uint32_t ms)
{
    uint8_t m = M_LEAVE;
    L(s);
    for (int pi = 0; pi < MAX_PEERS; pi++)
        if (s->peer[pi].up) send_msg(s, pi, 1, &m, 1);
    U(s);
    s->t.finish(s->t.self, ms);
}

uint32_t np_turned_away(NpSession *s)
{
    uint32_t r;
    L(s), r = s->t.turned_away(s->t.self) + s->rejected, U(s);
    return r;
}

uint32_t np_players_in(NpSession *s)
{
    uint32_t m = 1;
    L(s);
    for (int k = 1; k < s->players; k++)
        if (s->j0[k]) m |= 1u << k;
    U(s);
    return m;
}

void np_summary(NpSession *s, NpSummary *o)
{
    memset(o, 0, sizeof *o);
    L(s);
    o->checks_matched = s->matched, o->waits = s->waits, o->wait_ms = s->wait_ms, o->wait_max_ms = s->wait_max;
    o->turned_away = s->t.turned_away(s->t.self) + s->rejected, o->lost = s->t.lost(s->t.self);
    o->wake_us = s->t.wake_us ? s->t.wake_us(s->t.self) : 0.0;
    o->link = s->gone;
    for (int pi = 0; pi < MAX_PEERS; pi++)
        if (s->peer[pi].up) link_stats_add(&o->link, s->t.stats(s->t.self, pi));
    U(s);
}

void np_close(NpSession *s, uint32_t ms)
{
    if (!s) return;
    s->t.finish(s->t.self, ms);
    if (np_current() == s) np_mark_live(NULL);
    s->t.stop(s->t.self);
    np_release(s);
    np_channels_free(s);
    free(s->state);
    for (int i = 0; i < MAX_PEERS; i++) free(s->peer[i].theirs), free(s->peer[i].thave);
    free(s->flags), free(s->present), free(s->got), free(s->inp), free(s->mine), free(s->mhave), free(s->setup), free(s->own);
    free(s);
}
