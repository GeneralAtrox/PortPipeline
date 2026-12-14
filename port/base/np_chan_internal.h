#pragma once
#include "np_internal.h"
#include "port_addon.h"

enum { PREFIX = 23, HISTORY = 16 };
typedef struct Message {
    struct Message *next;
    int peer, len;
    uint8_t seat;
    uint8_t bytes[NET_MAX_MSG];
} Message;
typedef struct Sample {
    uint32_t tick;
    uint64_t hash[NP_BUCKET_MAX];
} Sample;
typedef struct Entity {
    struct Entity *next;
    NpStamp stamp;
} Entity;
typedef struct Channels {
    Message *head, *tail, *future, *last;
    unsigned queued;
    uint32_t reset;
    NpStamp stamp;
    NpTick cmds;
    Entity *entities[256];
    uint32_t ack[NP_MAX_PLAYERS], floor[NP_BUCKET_MAX], interval;
    uint16_t seq;
    uint8_t input[4][NP_MAX_INPUT];
    uint32_t recent, repeats, boundary, deferred;
    Sample history[HISTORY], reports[MAX_PEERS];
    uint32_t received, baseline_tick[MAX_PEERS][NP_BUCKET_MAX];
    uint8_t scratch[NP_BUCKET_BYTES], canonical[NP_BUCKET_BYTES];
} Channels;
void np_reconcile(NpSession *s, uint32_t tick);
void np_bucket_receive(NpSession *s, const Message *msg);
