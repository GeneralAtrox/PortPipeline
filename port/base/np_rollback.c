/* The game thread owns the eight pre-tick checkpoints. The transport can
 * append decisions while a checkpoint is being captured or replayed. */
#include "np_internal.h"
#include "save_state.h"
#include "session_priv.h"

static __declspec(thread) int silent;
int np_silent(void) { return silent || g_scrub_replaying; } /* a Scrubber preview is a replay nobody hears or sees */

static void *capture(void *ctx, uint32_t tick, size_t *bytes)
{
    (void)ctx;
    (void)tick;
    return save_state_snapshot(bytes);
}

static int restore(void *ctx, void *token)
{
    (void)ctx;
    return save_state_apply(token);
}

static void release(void *ctx, void *token)
{
    (void)ctx;
    save_state_free(token);
}

static int pack(void *ctx, uint8_t **buf, uint32_t *n)
{
    (void)ctx;
    return save_state_encode(0, buf, n);
}

static int unpack(void *ctx, const uint8_t *buf, uint32_t n)
{
    (void)ctx;
    SaveStateIn *in = save_state_decode(buf, n, NULL);
    int ok = in && save_state_apply(in);
    save_state_free(in);
    return ok;
}

void np_setup_ops(NpSession *s, int limit)
{
    NpRollbackOps *r = &s->g.rollback;
    if (s->g.addon) return;
    if (r->portable_ram && save_state_has_provider() && !(port_console.flags & PORT_CONSOLE_STATE_REPLAY)) {
        if (!r->capture && !r->restore && !r->release)
            r->capture = capture, r->restore = restore, r->release = release;
        if (!r->pack && !r->unpack) r->pack = pack, r->unpack = unpack;
    }
    s->portable = r->pack && r->unpack;
    if (s->portable && r->capture && r->restore && r->release && r->step_silent && limit >= 0)
        s->pred_max = limit && limit < 8 ? (uint32_t)limit : 8;
}

void np_record(NpSession *s, const NpTick *t)
{
    s->confirmed = t->tick;
    if (s->g.confirmed) s->g.confirmed(s->g.ctx, t);
}

static void discard(NpSession *s, Prediction *p)
{
    if (p->token) s->g.rollback.release(s->g.ctx, p->token);
    p->token = NULL;
}

void np_release(NpSession *s)
{
    for (unsigned i = 0; i < 8; i++) discard(s, &s->ring[i]);
}

static int checking(NpSession *s, uint32_t f)
{
    return s->every > 0 && s->g.hash && !(f % (uint32_t)s->every);
}

static int checkpoint(NpSession *s, Prediction *p, uint32_t f)
{
    size_t bytes = 0;
    discard(s, p);
    p->recording = session_inputs_deferred();
    if (p->recording) session_cursor(&p->cursor);
    p->token = s->g.rollback.capture(s->g.ctx, f, &bytes);
    if (p->token && checking(s,f)) p->hash = s->g.hash(s->g.ctx, f);
    return p->token != NULL;
}

/* Confirmed pads may have been appended after the pre-tick cursor. They
 * have their own timeline and must survive truncating speculative reads. */
static void truncate_reads(const Prediction *p)
{
    if (!p->recording) return;
    SessionCursor c = p->cursor, live;
    session_cursor(&live);
    c.bytes += live.len[PAD]-c.len[PAD] + live.len[OTHERS]-c.len[OTHERS];
    c.len[PAD] = live.len[PAD], c.len[OTHERS] = live.len[OTHERS];
    c.reads = live.reads, c.last = live.last;
    memcpy(c.other, live.other, sizeof c.other);
    memcpy(c.connected, live.connected, sizeof c.connected);
    memcpy(c.sticks, live.sticks, sizeof c.sticks);
    session_truncate(&c);
}

/* Lock held on entry and return. */
int np_predict(NpSession *s, uint32_t f, NpTick *out)
{
    uint32_t n = s->simulated - s->confirmed;
    Prediction *p = &s->ring[f%8];
    if (n >= s->pred_max || !s->ready || s->flags[f]) return 0;
    U(s);
    int ok = checkpoint(s, p, f);
    L(s);
    if (!ok) return 0;
    const NpTick *last = &s->ring[(f-1)%8].tick;
    *out = (NpTick){0};
    out->tick = f;
    out->present = (n ? last->present : s->present[f-1]) | 1u | (1u << s->slot);
    for (int i = 0; i < s->players; i++) {
        uint8_t *dst = out->input + i * s->isz;
        const uint8_t *prev = n ? last->input + i * s->isz : in_of(s, f-1, i);
        if (i == s->slot) memcpy(dst, own_at(s, f), (size_t)s->isz);
        else if (s->g.rollback.predict) s->g.rollback.predict(s->g.ctx, i, prev, dst);
        else memcpy(dst, prev, (size_t)s->isz);
    }
    p->tick = *out;
    return 1;
}

/* Rebuild all later tokens, including predictions still awaiting inputs. */
static int replay(NpSession *s, uint32_t start, int snapshot)
{
    Prediction *first = &s->ring[start%8];
    if (!snapshot && !s->g.rollback.restore(s->g.ctx, first->token)) return 0;
    if (start <= s->simulated) truncate_reads(first);
    size_t bytes = (size_t)s->players * (size_t)s->isz;
    for (uint32_t f = start; f <= s->simulated; f++) {
        Prediction *p = &s->ring[f%8];
        if (!checkpoint(s, p, f)) return 0;
        L(s);
        if (s->flags[f]) {
            p->tick.present = s->present[f];
            memcpy(p->tick.input, in_of(s, f, 0), bytes);
        }
        U(s);
        silent = 1;
        s->g.rollback.step_silent(s->g.ctx, &p->tick);
        silent = 0;
    }
    if (!snapshot) s->rollbacks++;
    return 1;
}

/* Advance the contiguous confirmed prefix. The steady-state path waits
 * only for the oldest decision when all prediction slots are occupied. */
int np_advance(NpSession *s, int drain, uint32_t timeout)
{
    uint32_t start = now_ms();
    if (s->end) return NP_STOP;
    if (s->host) return NP_GO;
    L(s);
    for (;;) {
        uint32_t f = s->confirmed + 1;
        if (s->checked && s->checked <= f) {
            if (s->checked != f || !np_state_load(s, f)) goto failed;
            s->checked = 0;
            U(s);
            int ok = replay(s, f, 1);
            L(s);
            if (!ok) goto failed;
            uint8_t ack[6] = {M_CHECK_OK};
            w32(ack+1, f);
            send_msg(s, 0, 1, ack, sizeof ack);
        }
        if (f > s->simulated) break;
        if (!(s->flags[f] & R_HAVE)) {
            if (!drain && s->simulated-s->confirmed < s->pred_max) break;
            if (s->host_left || s->host_lost || s->desync || now_ms()-start >= timeout) {
                s->end = s->desync ? NP_END_DESYNC : s->host_left ? NP_END_HOST_LEFT : NP_END_HOST_LOST;
                np_disconnect(s, 0);
                U(s);
                return NP_STOP;
            }
            U(s);
            if (s->g.idle) s->g.idle(s->g.ctx, NP_WAIT_HOST, now_ms()-start);
            else np_wait(s, 2);
            L(s);
            continue;
        }
        Prediction *p = &s->ring[f%8];
        int wrong = p->tick.present != s->present[f] ||
            memcmp(p->tick.input, in_of(s,f,0), (size_t)s->players*(size_t)s->isz);
        U(s);
        if (wrong && !replay(s, f, 0)) { L(s); goto failed; }
        discard(s, p);
        np_record(s, &p->tick);
        L(s);
        if (checking(s,f)) np_check(s, f, p->hash);
    }
    U(s);
    return NP_GO;
failed:
    s->end = NP_END_STATE;
    U(s);
    return NP_STOP;
}

int np_confirm(NpSession *s) { return np_advance(s, 1, s->timeout); }

int np_portable(const NpSession *s) { return s && s->portable; }
