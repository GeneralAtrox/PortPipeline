#pragma once
#include "netplay.h"
#ifdef __cplusplus
extern "C" {
#endif

enum { NP_CHAN_INPUT = 1, NP_CHAN_EVENT, NP_CHAN_STATE, NP_BUCKET_MAX = 32, NP_BUCKET_BYTES = 65536 };
typedef struct NpStamp {
    uint32_t tick, entity, field_mask, ack_tick;
    uint16_t sequence;
    uint8_t bucket, seat;
} NpStamp;

/* Invoked on the game thread, never in a network callback. Pack in canonical
 * entity order. When bucket_hash is absent the core hashes the full encoding.
 * The stamp is valid during client_apply, including on host receipt of RPCs. */
typedef struct PortAddonNetOps {
    uint8_t bucket_count;
    uint16_t reconcile_every; /* default port_console.tick_hz, or 30 */
    void (*host_tick)(void *ctx, uint32_t tick, const NpTick *cmds);
    void (*client_apply)(void *ctx, uint32_t tick, uint8_t chan, uint16_t kind, const void *buf, uint32_t len);
    uint64_t (*bucket_hash)(void *ctx, uint8_t bucket, uint32_t tick);
    int (*bucket_pack)(void *ctx, uint8_t bucket, int full_baseline, void *out, uint32_t cap);
    void (*bucket_unpack)(void *ctx, uint8_t bucket, const void *buf, uint32_t len);
} PortAddonNetOps;

uint64_t np_crc64(uint64_t crc, const void *data, size_t len);
/* Independent authoritative tick, no lockstep wait. Call on every peer.
 * Use the same tick basis on clients and host for digest comparisons. */
void np_chan_pump(NpSession *s, uint32_t tick);
int np_chan_send_input(NpSession *s, uint32_t tick, const void *record); /* input_size bytes */
int np_chan_send_event(NpSession *s, uint32_t tick, uint16_t kind, const void *data, uint32_t len);
int np_chan_send_state(NpSession *s, uint32_t tick, uint8_t bucket, uint32_t entity,
                       uint32_t mask, uint16_t kind, const void *data, uint32_t len);
const NpStamp *np_chan_stamp(const NpSession *s);
float np_interp_sample(uint32_t previous, uint32_t current, double render_tick);
#ifdef __cplusplus
}
#endif
