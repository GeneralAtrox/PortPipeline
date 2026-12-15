#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include "netplay.h"
#include "net_inputs.h"
#include "session.h"

enum { M_FAST = 1, M_SURE, M_WELCOME, M_SETUP, M_SETUP_END, M_HASH, M_READY, M_DESYNC, M_LEAVE, M_FULL,
       M_IDENT, M_REFUSE, M_RESYNC_STATE, M_CHECK, M_CHECK_OK, M_PREPARE, M_LOADED, M_COMMIT,
       M_CHANNEL, M_BUCKET, M_BASELINE, M_SEATS };
enum { BATCH_R = 200, BATCH_J = 250, BATCH_H = 150, PIECE = 1300, MAX_PEERS = NP_MAX_PLAYERS };
enum { R_HAVE = 1 };

typedef struct Peer {
    uint32_t loaded, dirty, epoch;
    uint32_t connected, repair, repairing, deadline, repaired;
    int up, slot;                /* slot: the seat it holds, 0 none */
    int setup_sent, leaving, lost;
    NetInputs out, in;
    uint32_t r_sent, ready_from;
    uint64_t *theirs;
    uint8_t *thave;
    uint32_t hcap;
    uint8_t seats_told;          /* the lobby seat mask last sent, 0 none */
} Peer;

typedef struct Prediction {
    void *token;
    SessionCursor cursor;
    NpTick tick;
    uint64_t hash;
    int recording;
} Prediction;

struct NpSession {
    NpGame g;
    volatile long revision, sample[8];
    uint8_t identity[85];
    char diagnostic[144];
    uint32_t rejected, first, rollbacks, resyncs, confirmed, simulated, pred_max;
    Prediction ring[8];
    uint32_t timeout, newest;
    int portable;
    uint8_t *state;
    uint32_t state_tick, state_len, state_raw, state_got, checked;
    uint32_t generation, prepared, committed, tag, participants;
    uint64_t gate_hash;
    int failed;
    struct Channels *channels;
    NpTransport t;
    int host, players, isz, rsz, delay, every, wait_first;
    const char *word;
    /* records, by tick: flags, present mask, the inputs that came (host: bit p), then players x input_size bytes */
    uint8_t *flags, *present, *got, *inp;
    uint32_t cap, last_final, own_next;
    /* hashes: this copy's by check number */
    uint64_t *mine;
    uint8_t *mhave;
    uint32_t mcap, h_last, matched;
    /* host */
    Peer peer[MAX_PEERS];
    int seat[NP_MAX_PLAYERS];    /* the peer in each seat, -1 none */
    uint32_t j0[NP_MAX_PLAYERS]; /* the tick each seat plays from, 0 not in */
    uint8_t *setup;
    uint32_t setup_len, refused_seen;
    int setup_set;
    NetStats gone;               /* links that have closed, added up */
    /* joiner */
    int slot, joined, welcomed, setup_end, ready, host_left, host_lost, full, refused, said_hello;
    uint32_t host_ticks, j_sent, setup_got, give_up_start, join_start;
    uint8_t *own;                /* this joiner's inputs by tick */
    uint32_t ocap;
    uint8_t seats;               /* joiner: the taken seats as a holding host told them, 0 not told */
    /* the end */
    NpEnd end;
    uint32_t desync, desync_theirs;
    uint64_t desync_a, desync_b;
    /* waits */
    uint32_t waits;
    double wait_ms, wait_max;
    uint64_t waited_us;
};

#define L(s) (s)->t.lock((s)->t.self)
#define U(s) (s)->t.unlock((s)->t.self)

static inline void w32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16), p[3] = (uint8_t)(v >> 24); }
static inline uint32_t r32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static inline void w64(uint8_t *p, uint64_t v) { w32(p, (uint32_t)v), w32(p + 4, (uint32_t)(v >> 32)); }
static inline uint64_t r64(const uint8_t *p) { return (uint64_t)r32(p) | (uint64_t)r32(p + 4) << 32; }


void say(NpSession *, const char *, ...);
void event(NpSession *, NpEventKind, int, int, uint32_t);
void rec(NpSession *, uint32_t);
uint8_t *in_of(NpSession *, uint32_t, int);
uint8_t *own_at(NpSession *, uint32_t);
void send_inputs(NpSession *, uint32_t);
void send_msg(NpSession *, int, int, const void *, int);
void service(NpSession *);
void np_tell_seats(NpSession *, int peer);
void hash_put(NpSession *, uint32_t, uint64_t);
int on_msg(void *, int, const uint8_t *, int, int);
void on_peer(void *, int, NetState, NetState);
void link_stats_add(NetStats *, const NetStats *);
uint32_t now_ms(void);
void np_identity(NpSession *, const NpConfig *);
int np_identical(NpSession *, int, const uint8_t *, int);
void np_setup_ops(NpSession *, int);
int np_state_send(NpSession *, int, uint32_t);
void np_state_recv(NpSession *, const uint8_t *, int);
int np_state_load(NpSession *, uint32_t);
int np_check(NpSession *, uint32_t, uint64_t);
void np_gate_recv(NpSession *, int, const uint8_t *, int);
int np_advance(NpSession *, int drain, uint32_t timeout);
void np_repair(NpSession *, uint32_t);
void np_disconnect(NpSession *, int);
int np_predict(NpSession *, uint32_t, NpTick *);
void np_release(NpSession *);
void np_record(NpSession *, const NpTick *);
int np_channel_recv(NpSession *, int, const uint8_t *, int, int);
int np_channels_init(NpSession *);
void np_channels_free(NpSession *);
void np_channels_reset(NpSession *, int);
void np_mark_live(NpSession *);
void np_publish(NpSession *);
void host_watch(NpSession *, uint32_t);
