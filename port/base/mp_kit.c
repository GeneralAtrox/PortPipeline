/* mp_kit.h. Picks travel on the session's own reliable link as one message type the core ignores, caught by a
 * transport wrapper so that netplay.c and np_wire.c are untouched.
 * Nearest existing: Vigilante8's port/src/online_room.inc (the same wrapper, for one game's roster). */
#include "mp_kit.h"
#include "np_internal.h"

enum { MP_MSG_PICK = 0xe1, PICK_HEAD = 4, MP_ROOMS = 4 };
typedef struct MpPick {
    int peer;
    uint32_t epoch, len; /* len 0: none. peer and epoch tie it to the link that sent it, not just the seat */
    u8 data[MP_PICK_MAX];
} MpPick;
typedef struct MpRoom {
    NpSession *s; /* NULL: the slot is free */
    void *self;
    void (*stop)(void *self);
    NpOnMessage on_msg;
    MpPreOps ops;
    void *user;
    int attached;
    MpPick pick[NP_MAX_PLAYERS]; /* host: by seat */
    MpPick sent;                 /* guest: what the host was last sent */
} MpRoom;
static MpRoom rooms[MP_ROOMS];

static MpRoom *room_of(const void *ctx)
{
    for (int i = 0; ctx && i < MP_ROOMS; i++)
        if (rooms[i].s == ctx) return &rooms[i];
    return NULL;
}

/* transport worker, lock held. The seat is the one netplay gave the link, never one the message claims. */
static int receive(void *ctx, int pi, const uint8_t *m, int len, int reliable)
{
    NpSession *s = (NpSession *)ctx;
    MpRoom *r = room_of(ctx);
    if (len < 1 || m[0] != MP_MSG_PICK) return r ? r->on_msg(ctx, pi, m, len, reliable) : on_msg(ctx, pi, m, len, reliable);
    if (!r || !reliable || !s->host || s->setup_set || pi < 0 || pi >= MAX_PEERS || len <= PICK_HEAD) return 1;
    const Peer *p = &s->peer[pi];
    uint32_t n = (uint32_t)m[2] | (uint32_t)m[3] << 8;
    if (p->up && p->slot > 0 && p->slot < s->players && n <= MP_PICK_MAX && (uint32_t)len == PICK_HEAD + n) {
        MpPick *k = &r->pick[p->slot];
        k->peer = pi, k->epoch = p->epoch, k->len = n;
        memcpy(k->data, m + PICK_HEAD, n);
    }
    return 1;
}

static void stop(void *self)
{
    for (int i = 0; i < MP_ROOMS; i++) {
        MpRoom *r = &rooms[i];
        if (!r->s || r->self != self) continue;
        r->stop(self); /* the worker has ended when this returns */
        memset(r, 0, sizeof *r);
        return;
    }
}

int mp_pre_open(NpTransport *t, const NpConfig *c, const uint8_t digest[NET_DIGEST], NpOnMessage msg,
                NpOnPeer peer, void *ctx, void (*log)(void *, const char *), void *log_ctx)
{
    MpRoom *r = NULL;
    for (int i = 0; !r && i < MP_ROOMS; i++)
        if (!rooms[i].s) r = &rooms[i];
    if (!r) {
        if (log) log(log_ctx, "mp: too many rooms are open");
        return -1;
    }
    memset(r, 0, sizeof *r);
    r->s = (NpSession *)ctx, r->on_msg = msg;
    if (np_udp_transport(t, c, digest, receive, peer, ctx, log, log_ctx)) {
        r->s = NULL;
        return -1;
    }
    r->self = t->self, r->stop = t->stop, t->stop = stop;
    return 0;
}

void mp_pre_attach(NpSession *s, const MpPreOps *ops, void *user)
{
    MpRoom *r = room_of(s);
    if (!r || !ops) {
        if (s) say(s, "mp: no pick exchange: the room was not opened through mp_pre_open");
        return;
    }
    L(s);
    r->ops = *ops, r->user = user, r->attached = 1, r->sent.len = 0;
    U(s);
}

static MpRoom *exchange(const NpSession *s)
{
    MpRoom *r = room_of(s);
    return r && r->attached && r->ops.build_local_pick && r->ops.pick_bytes && r->ops.pick_bytes <= MP_PICK_MAX ? r : NULL;
}

int mp_pre_submit_local(NpSession *s)
{
    MpRoom *r = exchange(s);
    if (!r) return -1;
    uint32_t n = r->ops.pick_bytes;
    u8 m[PICK_HEAD + MP_PICK_MAX] = {0};
    m[0] = MP_MSG_PICK, m[2] = (u8)n, m[3] = (u8)(n >> 8);
    if (np_is_host(s)) return s->setup_set ? -1 : 1; /* the host's own is built at the commit */
    r->ops.build_local_pick(m + PICK_HEAD, r->user);
    int result = 1;
    L(s);
    const Peer *p = &s->peer[0];
    if (s->welcomed) result = -1;
    else if (!p->up) result = 0;
    else if (r->sent.len != n || r->sent.epoch != p->epoch || memcmp(r->sent.data, m + PICK_HEAD, n)) {
        if (s->t.send(s->t.self, 0, 1, m, (int)(PICK_HEAD + n))) result = 0;
        else {
            r->sent.len = n, r->sent.epoch = p->epoch;
            memcpy(r->sent.data, m + PICK_HEAD, n);
        }
    }
    U(s);
    return result;
}

int mp_pre_host_commit(NpSession *s)
{
    MpRoom *r = exchange(s);
    if (!r || !r->ops.assemble_setup || !np_is_host(s) || s->setup_set) return -1;
    np_service(s); /* a player who has gone empties its seat first */
    if (s->end) return -1;
    uint32_t n = r->ops.pick_bytes, present = 1, len = 0, got = 0;
    u8 *picks = (u8 *)calloc(NP_MAX_PLAYERS, n), *blob = (u8 *)malloc(NP_MAX_SETUP);
    int result = picks && blob ? 1 : -1;
    if (result == 1) {
        r->ops.build_local_pick(picks, r->user);
        L(s);
        for (int k = 1; k < s->players; k++) {
            int pi = s->seat[k];
            if (pi < 0) continue;
            const MpPick *pick = &r->pick[k];
            present |= 1u << k;
            if (pick->len != n || pick->peer != pi || pick->epoch != s->peer[pi].epoch) result = 0;
            else memcpy(picks + (size_t)k * n, pick->data, n);
        }
        U(s);
    }
    if (result == 1) {
        len = r->ops.assemble_setup(picks, present, blob, NP_MAX_SETUP, r->user);
        if (!len || len > NP_MAX_SETUP) result = -1;
    }
    if (result == 1) {
        np_set_setup(s, blob, len);
        if (!np_setup(s, &got) || got != len) result = -1;
        else say(s, "mp: setup of %u bytes sealed for seats %x", len, present);
    }
    free(picks), free(blob);
    return result;
}

void mp_menu_gate_pads(HostPad *pads, u32 max_pads, u32 present_mask, u32 *joined_mask, MpGatePhase phase)
{
    static const HostPad none = {0};
    u32 present = present_mask | 1u, joined = joined_mask ? (*joined_mask & present) | 1u : present;
    for (u32 p = 0; pads && p < max_pads && p < 32u; p++) {
        u32 bit = 1u << p;
        if (!(present & bit)) pads[p] = none;
        else if (!p) continue;
        else if (phase == MP_PHASE_PRIVATE_SELECT) pads[p].buttons &= ~HOST_PAD_B, joined |= bit;
        else if (phase == MP_PHASE_COUCH_DROPIN && !(joined & bit)) {
            u32 start = pads[p].buttons & HOST_PAD_START;
            pads[p] = none, pads[p].buttons = start;
            if (start) joined |= bit;
        } else if (!(joined & bit) || (phase != MP_PHASE_COUCH_DROPIN && phase != MP_PHASE_ACTIVE_PLAY)) pads[p] = none;
    }
    if (joined_mask) *joined_mask = joined;
}

static struct {
    MpSavePolicy policy;
    void *user;
    const NpSession *session; /* whose receipts `last` counts */
    u32 last;
} save;

void mp_save_register(const MpSavePolicy *policy, void *user)
{
    memset(&save, 0, sizeof save);
    if (policy) save.policy = *policy, save.user = user;
}

int mp_save_seed(const u8 *seed, u32 len)
{
    save.session = NULL, save.last = 0;
    return save.policy.apply_seed && seed && len && save.policy.apply_seed(seed, len, save.user) != 0;
}

uint32_t np_confirmed_tick(const NpSession *s) { return !s ? 0 : s->channels ? UINT32_MAX : s->confirmed; }

int mp_save_commit_confirmed(u32 tick, u32 receipt_seq, const u8 *payload, u32 len, int is_shared_coop_slot)
{
    NpSession *s = np_current();
    if (!s || !save.policy.write_persistent || (len && !payload)) return MP_SAVE_REFUSED;
    if (save.session != s) save.session = s, save.last = 0;
    if (np_silent()) return MP_SAVE_LATER;
    /* a late joiner replaying the host's history earned none of it */
    if (tick < np_first_tick(s) || (!np_is_host(s) && tick <= np_host_ticks(s))) return MP_SAVE_REFUSED;
    if (receipt_seq <= save.last) return MP_SAVE_REFUSED;
    if (tick > np_confirmed_tick(s)) return MP_SAVE_LATER;
    if (!save.policy.write_persistent(payload, len, is_shared_coop_slot, save.user)) return MP_SAVE_LATER;
    save.last = receipt_seq;
    say(s, "mp: %s receipt %u from tick %u saved (%u bytes%s)", save.policy.game_id ? save.policy.game_id : "game",
        receipt_seq, tick, len, is_shared_coop_slot ? ", shared co-op" : "");
    return MP_SAVE_COMMITTED;
}

int mp_save_solo_sanitize(u8 *save_buf, u32 *inout_len)
{
    if (!save.policy.sanitize_solo) return 0;
    if (!save_buf || !inout_len) return -1;
    u32 had = *inout_len;
    return save.policy.sanitize_solo(save_buf, inout_len, save.user) && *inout_len <= had ? 1 : -1;
}

int mp_save_on_load(u8 *save_buf, u32 *inout_len)
{
    if (np_current() || port_coop_players() >= 2) return 0;
    return mp_save_solo_sanitize(save_buf, inout_len);
}
