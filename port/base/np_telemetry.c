#include <windows.h>
#include "np_internal.h"

/* Scene dumps run on the game thread. A modal or diagnostics reader can
 * read a coherent sample without acquiring the transport lock. */
static __declspec(thread) NpSession *active;
void np_mark_live(NpSession *s) { active = s; }
NpSession *np_current(void) { return active; }

/* One writer (game thread, lock held). Sequence is odd during publication.
 * Interlocked words also keep 32-bit builds free of torn reads. */
void np_publish(NpSession *s)
{
    NetStats stats = {0};
    uint32_t peers = 0;
    for (int i = 0; i < MAX_PEERS; i++) {
        if (!s->peer[i].up || (s->host && !s->peer[i].setup_sent)) continue;
        peers++;
        link_stats_add(&stats, s->t.stats(s->t.self, i));
    }
    uint32_t loss = stats.sent ? (uint32_t)(100ull * stats.retransmits / stats.sent) : 0;
    uint32_t values[] = {peers, stats.rtt_ms, stats.jitter_ms, loss, (uint32_t)s->delay,
                         s->pred_max, s->rollbacks, s->resyncs};
    InterlockedIncrement(&s->revision);
    for (int i = 0; i < 8; i++) InterlockedExchange(&s->sample[i], (LONG)values[i]);
    InterlockedIncrement(&s->revision);
}

void np_telemetry(NpSession *s, NpTelemetry *out)
{
    if (!s) {
        memset(out, 0, sizeof *out);
        out->mode = "offline";
        return;
    }
    LONG seq;
    uint32_t v[8];
    do {
        seq = InterlockedCompareExchange(&s->revision, 0, 0);
        for (int i = 0; i < 8; i++) v[i] = (uint32_t)InterlockedCompareExchange(&s->sample[i], 0, 0);
    } while ((seq & 1) || seq != InterlockedCompareExchange(&s->revision, 0, 0));
    out->peers = v[0], out->rtt_ms = v[1], out->jitter_ms = v[2], out->loss_pct = v[3];
    out->delay_ticks = v[4], out->pred_window = v[5], out->rollbacks = v[6], out->resyncs = v[7];
    out->mode = s->channels ? "authoritative" : v[5] ? "rollback" : "lockstep";
}

/* A guest has only one transport peer. Count the seats in the latest
 * host decision, including our seat while catching up. */
uint32_t np_room_players(NpSession *s)
{
    if (!s) return 0;
    NpTelemetry t;
    np_telemetry(s, &t);
    if (s->host) return 1 + t.peers;
    L(s);
    uint32_t mask = s->newest && s->newest < s->cap ? s->present[s->newest] : 1;
    if (s->joined) mask |= 1u << s->slot;
    U(s);
    uint32_t count = 0;
    for (; mask; mask &= mask - 1) count++;
    return count;
}

uint32_t now_ms(void) { return (uint32_t)GetTickCount64(); }

int np_join_code(NpSession *s, char *code, int cap)
{
    if (!s || !s->t.join_code || !code || cap <= 0) return 0;
    L(s);
    int r = s->t.join_code(s->t.self, code, cap);
    U(s);
    return r;
}

int np_punch(NpSession *s, const char *code)
{
    if (!s || !s->host || !s->t.punch || !code) return 0;
    L(s);
    int r = s->t.punch(s->t.self, code);
    U(s);
    return r;
}
