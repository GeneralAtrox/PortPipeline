#include "np_internal.h"

/* Only the game thread may release a gate. A packet arriving early is
 * remembered, but never interpreted as a local load completing. */
void np_gate_recv(NpSession *s, int pi, const uint8_t *m, int len)
{
    if (len < 5) return;
    uint32_t id = r32(m+1);
    Peer *p = &s->peer[pi];
    if (s->host) {
        if (*m == M_CHECK_OK && len == 6 && id && p->repairing == id) {
            p->repairing = p->deadline = 0;
            p->repaired = id;
        }
        if (*m == M_LOADED && len == 17 && id == s->generation && (s->participants >> pi & 1)) {
            if (s->tag != r32(m+5) || s->gate_hash != r64(m+9)) s->failed = 1;
            p->loaded = id;
        }
    } else if (*m == M_PREPARE && len == 17) {
        s->prepared = id, s->tag = r32(m+5), s->gate_hash = r64(m+9);
    } else if (*m == M_COMMIT && len == 6) {
        s->committed = id, s->failed = !m[5];
    } else if (s->portable && *m == M_CHECK_OK && len == 6) {
        if (m[5]) s->checked = id;
        else s->matched++;
    }
}

void np_disconnect(NpSession *s, int pi)
{
    Peer *p = &s->peer[pi];
    if (p->leaving) return;
    p->leaving = 1;
    if (s->t.close_peer) s->t.close_peer(s->t.self, pi);
}

static void pause_gate(NpSession *s, uint32_t since)
{
    U(s);
    if (s->g.idle) s->g.idle(s->g.ctx, NP_WAIT_HOST, now_ms() - since);
    else np_wait(s, 5);
    L(s);
}

/* Hash histories handle either arrival order. No peer wait on a check.
 * The game thread sends repairs at the NEXT pre-tick boundary. Reliable
 * ordering places the snapshot before record f. Fast records resume on ACK. */
int np_check(NpSession *s, uint32_t f, uint64_t hash)
{
    hash_put(s, f, hash);
    return NP_GO;
}

void np_repair(NpSession *s, uint32_t f)
{
    for (int i = 0; i < MAX_PEERS; i++) {
        Peer *p = &s->peer[i];
        if (!p->up || p->leaving || !p->repair) continue;
        uint32_t epoch = p->epoch;
        say(s, "netplay: resync tick %u seat %d at boundary %u", p->repair, p->slot, f);
        if (!np_state_send(s, i, f)) {
            if (epoch == p->epoch && p->up) {
                if (!p->deadline) p->deadline = now_ms() + s->timeout;
                say(s, "netplay: snapshot unavailable, retrying at next boundary");
            }
            continue;
        }
        uint8_t ok[6] = {M_CHECK_OK};
        w32(ok+1, f);
        ok[5] = 1;
        if (s->t.send(s->t.self, i, 1, ok, sizeof ok)) {
            if (!p->deadline) p->deadline = now_ms() + s->timeout;
            continue;
        }
        p->repair = 0;
        p->repairing = f;
        p->deadline = now_ms() + s->timeout;
    }
}

static int pending(NpSession *s, uint32_t id)
{
    for (int i = 0; i < MAX_PEERS; i++) {
        Peer *p = &s->peer[i];
        if (!(s->participants >> i & 1)) continue;
        if (!p->up || p->leaving || !p->setup_sent) s->failed = 1;
        if (p->loaded != id) return 1;
    }
    return 0;
}

int np_barrier(NpSession *s, uint32_t tag, uint64_t hash, uint32_t timeout)
{
    uint32_t start = now_ms();
    uint8_t m[17] = {M_PREPARE};
    if (np_advance(s, 1, timeout) != NP_GO) return NP_STOP;
    L(s);
    w32(m+5, tag), w64(m+9, hash);
    if (s->host) {
        uint32_t id = ++s->generation;
        s->tag = tag, s->gate_hash = hash, s->participants = 0, s->failed = 0;
        w32(m+1, id);
        for (int i = 0; i < MAX_PEERS; i++)
            if (s->peer[i].up && s->peer[i].setup_sent && !s->peer[i].leaving) {
                s->participants |= 1u << i;
                send_msg(s, i, 1, m, sizeof m);
            }
        while (pending(s, id) && !s->failed) {
            if (now_ms() - start >= timeout) { s->failed = 1; break; }
            pause_gate(s, start);
        }
        m[0] = M_COMMIT, m[5] = !s->failed;
        for (int i = 0; i < MAX_PEERS; i++)
            if (s->participants >> i & 1) send_msg(s, i, 1, m, 6);
        s->participants = 0;
    } else {
        while (s->prepared == s->generation && !s->host_lost && !s->host_left && now_ms() - start < timeout)
            pause_gate(s, start);
        if (s->prepared == s->generation) { s->failed = 1; goto done; }
        s->generation = s->prepared;
        w32(m+1, s->generation);
        m[0] = M_LOADED;
        send_msg(s, 0, 1, m, sizeof m);
        while (s->committed != s->generation && !s->host_lost && !s->host_left && now_ms() - start < timeout)
            pause_gate(s, start);
        if (s->committed != s->generation) { s->failed = 1; goto done; }
    }
done:
    if (s->failed) {
        s->end = s->host_left ? NP_END_HOST_LEFT : s->host_lost ? NP_END_HOST_LOST : NP_END_BARRIER;
        for (int i = 0; i < MAX_PEERS; i++)
            if (s->peer[i].up) np_disconnect(s, i);
    }
    int result = s->failed ? NP_STOP : NP_GO;
    U(s);
    return result;
}
