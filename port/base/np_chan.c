#include "np_chan_internal.h"

int np_channels_init(NpSession *s)
{
    const PortAddonNetOps *ops = s->g.addon;
    if (!ops) return 1;
    if (!ops->bucket_count || ops->bucket_count > NP_BUCKET_MAX || !ops->bucket_pack || !ops->bucket_unpack) return 0;
    Channels *c = calloc(1, sizeof *c);
    if (!c) return 0;
    c->interval = ops->reconcile_every ? ops->reconcile_every : port_console.tick_hz ? port_console.tick_hz : 30;
    s->channels = c;
    return 1;
}

void np_channels_reset(NpSession *s, int pi)
{
    Channels *c = s->channels;
    if (!c) return;
    Message **link = &c->head;
    c->tail = NULL;
    while (*link) {
        Message *m = *link;
        if (m->peer == pi) {
            *link = m->next;
            free(m);
            c->queued--;
        } else {
            c->tail = m;
            link = &m->next;
        }
    }
    c->reset |= 1u << pi;
}

void np_channels_free(NpSession *s)
{
    Channels *c = s->channels;
    if (!c) return;
    for (int i = 0; i < MAX_PEERS; i++) np_channels_reset(s, i);
    for (int i = 0; i < 256; i++)
        while (c->entities[i]) {
            Entity *e = c->entities[i];
            c->entities[i] = e->next;
            free(e);
        }
    while (c->future) {
        Message *m = c->future;
        c->future = m->next;
        free(m);
    }
    free(c);
}

int np_channel_recv(NpSession *s, int pi, const uint8_t *m, int len, int reliable)
{
    Channels *c = s->channels;
    if (!c || len > NET_MAX_MSG || (s->host ? !s->peer[pi].setup_sent : !s->welcomed)) return 1;
    if (*m == M_CHANNEL) {
        if (len < PREFIX || (m[1] != NP_CHAN_EVENT && m[1] != (s->host ? NP_CHAN_INPUT : NP_CHAN_STATE))) return 1;
        if (reliable != (m[1] == NP_CHAN_EVENT || (m[1] == NP_CHAN_STATE && !(r32(m+5)%c->interval)))) return 1;
    } else if (!reliable || (s->host ? *m != M_BUCKET : *m != M_BASELINE && (*m != M_BUCKET || len != 5))) return 1;
    if (c->queued >= 1024) return !reliable;
    Message *msg = malloc(sizeof *msg);
    if (!msg) return !reliable;
    msg->next = NULL, msg->peer = pi, msg->len = len;
    msg->seat = (uint8_t)s->peer[pi].slot;
    memcpy(msg->bytes, m, (size_t)len);
    if (c->tail) c->tail->next = msg;
    else c->head = msg;
    c->tail = msg;
    c->queued++;
    return 1;
}

static int publish(NpSession *s, uint32_t tick, uint8_t chan, uint16_t kind, uint8_t bucket,
                   uint32_t entity, uint32_t mask, const void *buf, uint32_t len)
{
    if (!s->channels || len > NET_MAX_MSG - PREFIX || (len && !buf)) return 0;
    uint8_t m[NET_MAX_MSG] = {M_CHANNEL, chan, bucket, (uint8_t)kind, (uint8_t)(kind >> 8)};
    uint16_t seq = ++s->channels->seq;
    w32(m+5, tick), w32(m+9, entity), w32(m+13, mask);
    m[17] = (uint8_t)seq, m[18] = (uint8_t)(seq >> 8);
    if (len) memcpy(m+PREFIX, buf, len);
    int ok = 1;
    int ordered = chan == NP_CHAN_EVENT || (chan == NP_CHAN_STATE && !(tick%s->channels->interval));
    L(s);
    for (int i = 0; i < MAX_PEERS; i++) {
        if (!s->peer[i].up || (s->host && !s->peer[i].setup_sent)) continue;
        w32(m+19, s->channels->ack[i]);
        if (s->t.send(s->t.self, i, ordered, m, PREFIX + (int)len)) ok = 0;
    }
    U(s);
    return ok;
}

int np_chan_send_input(NpSession *s, uint32_t tick, const void *record)
{
    Channels *c = s->channels;
    if (!c || s->host || !record) return 0;
    memmove(c->input+1, c->input, 3*sizeof c->input[0]);
    memcpy(c->input, record, (size_t)s->isz);
    if (tick != c->recent + 1) c->repeats = 0;
    if (c->repeats < 4) c->repeats++;
    uint32_t count = c->repeats;
    c->recent = tick;
    return publish(s, tick, NP_CHAN_INPUT, 0, 0, 0, count, c->input, count * NP_MAX_INPUT);
}

int np_chan_send_event(NpSession *s, uint32_t tick, uint16_t kind, const void *buf, uint32_t len)
{
    return publish(s, tick, NP_CHAN_EVENT, kind, 0, 0, 0, buf, len);
}

int np_chan_send_state(NpSession *s, uint32_t tick, uint8_t bucket, uint32_t entity,
                       uint32_t mask, uint16_t kind, const void *buf, uint32_t len)
{
    return s->host && s->channels && bucket < s->g.addon->bucket_count &&
           publish(s, tick, NP_CHAN_STATE, kind, bucket, entity, mask, buf, len);
}

static int newer(Channels *c, NpStamp t)
{
    if (t.tick <= c->floor[t.bucket]) return 0;
    Entity **e = &c->entities[t.entity % 256];
    while (*e && ((*e)->stamp.entity != t.entity || (*e)->stamp.bucket != t.bucket)) e = &(*e)->next;
    if (!*e) {
        *e = calloc(1, sizeof **e);
        if (!*e) return 0;
    } else {
        NpStamp old = (*e)->stamp;
        if (t.tick < old.tick || (t.tick == old.tick && (int16_t)(t.sequence-old.sequence) <= 0)) return 0;
    }
    (*e)->stamp = t;
    return 1;
}

static void deliver(NpSession *s, Message *msg)
{
    Channels *c = s->channels;
    uint8_t *m = msg->bytes;
    if (*m != M_CHANNEL) { np_bucket_receive(s, msg); return; }
    uint32_t len = (uint32_t)msg->len - PREFIX;
    NpStamp t = {r32(m+5), r32(m+9), r32(m+13), r32(m+19), (uint16_t)(m[17] | m[18]<<8), m[2], msg->seat};
    if (m[1] == NP_CHAN_INPUT) {
        uint32_t count = t.field_mask;
        if (!t.seat || !count || count > 4 || len != count * NP_MAX_INPUT || count > t.tick) return;
        while (count--) {
            uint32_t tick = t.tick-count;
            if (tick <= c->ack[msg->peer]) continue;
            c->ack[msg->peer] = tick;
            memcpy(c->cmds.input + t.seat*s->isz, m+PREFIX+count*NP_MAX_INPUT, (size_t)s->isz);
            c->cmds.present |= 1u << t.seat;
            c->stamp = t;
            if (s->g.addon->client_apply)
                s->g.addon->client_apply(s->g.ctx, tick, NP_CHAN_INPUT, 0, m+PREFIX+count*NP_MAX_INPUT, (uint32_t)s->isz);
        }
        return;
    }
    if (m[1] == NP_CHAN_STATE && (t.bucket >= s->g.addon->bucket_count || !newer(c,t))) return;
    c->stamp = t;
    if (s->g.addon->client_apply)
        s->g.addon->client_apply(s->g.ctx, t.tick, m[1], (uint16_t)(m[3] | m[4]<<8), m+PREFIX, len);
}

/* A newer datagram can overtake the reliable end-of-tick marker. Hold
 * only those future states, bounded just like the receive queue. */
static void dispatch(NpSession *s, Message *msg)
{
    Channels *c = s->channels;
    uint8_t *m = msg->bytes;
    if (!s->host && *m == M_CHANNEL && m[1] == NP_CHAN_STATE && r32(m+5) > c->boundary) {
        if (c->deferred >= 1024) { free(msg); return; }
        msg->next = NULL;
        if (c->last) c->last->next = msg;
        else c->future = msg;
        c->last = msg;
        c->deferred++;
        return;
    }
    if (!s->host && *m == M_BUCKET && msg->len == 5) {
        uint32_t tick = r32(m+1);
        if (tick >= c->boundary) {
            np_reconcile(s, tick);
            c->boundary = tick + c->interval;
            Message *next = c->future;
            c->future = c->last = NULL;
            c->deferred = 0;
            while (next) {
                Message *held = next;
                next = held->next;
                dispatch(s, held);
            }
        }
    } else deliver(s, msg);
    free(msg);
}

void np_chan_pump(NpSession *s, uint32_t tick)
{
    Channels *c = s->channels;
    if (!c) return;
    L(s);
    if (s->host) { host_watch(s, tick); service(s); }
    if (!s->host && !c->boundary) c->boundary = (s->host_ticks/c->interval + 1)*c->interval;
    uint32_t seats = 1;
    for (int i = 0; i < MAX_PEERS; i++) {
        if (c->reset >> i & 1) {
            c->ack[i] = c->reports[i].tick = 0;
            memset(c->baseline_tick[i], 0, sizeof c->baseline_tick[i]);
        }
        if (s->peer[i].up && s->peer[i].setup_sent) seats |= 1u << s->peer[i].slot;
    }
    c->cmds.present &= seats;
    c->reset = 0;
    Message *next = c->head;
    c->head = c->tail = NULL;
    c->queued = 0;
    U(s);
    while (next) {
        Message *msg = next;
        next = msg->next;
        dispatch(s, msg);
    }
    c->cmds.tick = tick;
    c->cmds.present |= 1;
    if (s->host && s->g.addon->host_tick) s->g.addon->host_tick(s->g.ctx, tick, &c->cmds);
    if (s->host) np_reconcile(s, tick);
    L(s);
    if (s->host) s->last_final = s->simulated = tick;
    np_publish(s);
    U(s);
}

const NpStamp *np_chan_stamp(const NpSession *s) { return s->channels ? &s->channels->stamp : NULL; }

float np_interp_sample(uint32_t previous, uint32_t current, double t)
{
    if (current <= previous || t >= current) return 1;
    return t <= previous ? 0 : (float)((t-previous)/(current-previous));
}
