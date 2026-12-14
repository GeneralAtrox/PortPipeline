/* CRC-64/ECMA-182, canonical bytes only. Never hash container addresses. */
#include "np_chan_internal.h"

uint64_t np_crc64(uint64_t crc, const void *data, size_t len)
{
    const uint8_t *p = data;
    while (len--) {
        crc ^= (uint64_t)*p++ << 56;
        for (int i = 0; i < 8; i++)
            crc = (crc << 1) ^ ((crc >> 63) ? UINT64_C(0x42f0e1eba9ea3693) : 0);
    }
    return crc;
}

void np_bucket_receive(NpSession *s, const Message *msg)
{
    const uint8_t *m = msg->bytes;
    const PortAddonNetOps *ops = s->g.addon;
    Channels *c = s->channels;
    if (*m == M_BUCKET && msg->len == 5 + 8*ops->bucket_count) {
        Sample *report = &c->reports[msg->peer];
        report->tick = r32(m+1);
        for (unsigned i = 0; i < ops->bucket_count; i++) report->hash[i] = r64(m+5+8*i);
    } else if (*m == M_BASELINE && msg->len >= 14 && m[1] < ops->bucket_count) {
        uint32_t tick = r32(m+2), size = r32(m+6), offset = r32(m+10);
        uint32_t n = (uint32_t)msg->len - 14;
        if (!offset) c->received = 0;
        if (size > NP_BUCKET_BYTES || offset != c->received || offset > size || n > size-offset) return;
        memcpy(c->scratch+offset, m+14, n);
        c->received += n;
        if (c->received == size && tick >= c->floor[m[1]]) {
            ops->bucket_unpack(s->g.ctx, m[1], c->scratch, size);
            c->floor[m[1]] = tick;
            s->resyncs++;
        }
    }
}

static int baseline(NpSession *s, int pi, uint8_t bucket, uint32_t tick)
{
    uint8_t m[14 + PIECE] = {M_BASELINE, bucket};
    uint8_t *data = s->channels->scratch;
    int bytes = s->g.addon->bucket_pack(s->g.ctx, bucket, 1, data, NP_BUCKET_BYTES);
    if (bytes < 0 || bytes > NP_BUCKET_BYTES) return 0;
    w32(m+2, tick), w32(m+6, (uint32_t)bytes);
    int ok = 1;
    L(s);
    for (int at = 0; ok && (at < bytes || !at); at += PIECE) {
        int n = bytes-at < PIECE ? bytes-at : PIECE;
        w32(m+10, (uint32_t)at);
        memcpy(m+14, data+at, (size_t)n);
        ok = s->peer[pi].setup_sent && !s->t.send(s->t.self, pi, 1, m, 14+n);
    }
    U(s);
    if (ok) {
        s->channels->baseline_tick[pi][bucket] = tick;
        s->resyncs++;
    }
    return ok;
}

static int digest(NpSession *s, Sample *sample, uint32_t tick)
{
    const PortAddonNetOps *ops = s->g.addon;
    for (uint8_t i = 0; i < ops->bucket_count; i++) {
        if (ops->bucket_hash) sample->hash[i] = ops->bucket_hash(s->g.ctx, i, tick);
        else {
            uint8_t *data = s->channels->canonical;
            int n = ops->bucket_pack(s->g.ctx, i, 1, data, NP_BUCKET_BYTES);
            if (n < 0 || n > NP_BUCKET_BYTES) return 0;
            sample->hash[i] = np_crc64(0, data, (size_t)n);
        }
    }
    sample->tick = tick;
    return 1;
}

void np_reconcile(NpSession *s, uint32_t tick)
{
    Channels *c = s->channels;
    uint8_t count = s->g.addon->bucket_count;
    if (tick && !(tick % c->interval)) {
        Sample *sample = &c->history[tick/c->interval % HISTORY];
        int valid = digest(s, sample, tick);
        if (!s->host && valid) {
            uint8_t m[5 + NP_BUCKET_MAX*8] = {M_BUCKET};
            w32(m+1, tick);
            for (unsigned i = 0; i < count; i++) w64(m+5+8*i, sample->hash[i]);
            L(s);
            send_msg(s, 0, 1, m, 5+8*count);
            U(s);
        }
    }
    if (!s->host) return;
    for (int pi = 0; pi < MAX_PEERS; pi++) {
        Sample *report = &c->reports[pi];
        Peer *p = &s->peer[pi];
        L(s);
        if (!p->up || !p->setup_sent) { U(s); continue; }
        if (report->tick && report->tick <= tick) {
            Sample *sample = &c->history[report->tick/c->interval % HISTORY];
            /* A second check can cross a baseline in flight. A reliable
             * baseline already supersedes every report through its tick. */
            for (unsigned i = 0; i < count; i++) {
                if (sample->tick != report->tick || report->tick <= c->baseline_tick[pi][i] ||
                    sample->hash[i] == report->hash[i]) continue;
                say(s, "netplay: bucket %u differs at tick %u, replacing at %u", i, report->tick, tick);
                p->dirty |= 1u << i;
            }
            report->tick = 0;
        }
        uint32_t dirty = p->dirty;
        p->dirty = 0;
        U(s);
        for (uint8_t i = 0; i < count; i++)
            if ((dirty >> i & 1) && !baseline(s, pi, i, tick)) {
                L(s);
                p->dirty |= 1u << i;
                U(s);
            }
    }
    if (tick && !(tick % c->interval)) {
        uint8_t mark[5] = {M_BUCKET};
        w32(mark+1, tick);
        L(s);
        for (int i = 0; i < MAX_PEERS; i++)
            if (s->peer[i].up && s->peer[i].setup_sent)
                send_msg(s, i, 1, mark, sizeof mark);
        U(s);
    }
}
