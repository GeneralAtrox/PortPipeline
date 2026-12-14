#pragma once
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include "netplay.h"
#include "np_discover.h"
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "bcrypt.lib")

#define PEERS NP_MAX_PLAYERS
#define TEST_HELD 4096
#define QUEUE_MAX 65536          /* reliable messages waiting past a link's window before that link is given up */

typedef struct Msg { uint16_t len; uint8_t data[NET_MAX_MSG]; } Msg;
typedef struct NpUdp NpUdp;

typedef struct UPeer {
    NpUdp *u;
    NetLink *link;
    struct sockaddr_in addr;
    int bound;
    uint32_t closing;
    NetState last;
    Msg **q;                     /* the queue past the window: a ring of q_cap */
    uint32_t q_head, q_count, q_cap;
    uint8_t held[NET_MAX_MSG];   /* a message the session had no room for yet */
    int held_len, held_rel;
} UPeer;

typedef struct Door { NpUdp *u; struct sockaddr_in to; } Door;

typedef struct Held { uint32_t due; int len; struct sockaddr_in to; uint8_t data[NET_MAX_PACKET]; } Held;

struct NpUdp {
    SRWLOCK lock;
    SOCKET s;
    int hosting, joining, wsa;
    struct sockaddr_in join_addr;
    UPeer peer[PEERS];
    NetLink *door;
    Door door_route;
    uint32_t turned_away_before; /* doors before this one */
    uint8_t digest[NET_DIGEST];
    uint32_t drop_ms;
    NpOnMessage on_msg;
    NpOnPeer on_peer;
    void *ctx;
    void (*log)(void *, const char *);
    void *log_ctx;
    HANDLE heard, thread, wake;
    WSAEVENT input;
    NpDiscovery *advert;
    struct Nat *nat;
    volatile LONG stop;
    LARGE_INTEGER freq;
    volatile LONG64 signaled, elapsed;
    volatile LONG samples;
    Held *test;
    int loss, lag, jitter;
    uint32_t lost, blackout;
    int blacking_out;
};

static inline uint32_t now_ms(NpUdp *u)
{
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (uint32_t)(c.QuadPart * 1000 / u->freq.QuadPart);
}
static inline uint32_t rnd(uint32_t below)
{
    uint32_t r = 0;
    BCryptGenRandom(NULL, (PUCHAR)&r, sizeof r, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    return below ? r % below : r;
}
void test_tick(NpUdp *, uint32_t, int);
void peer_carrier(void *, const uint8_t *, int);
void door_carrier(void *, const uint8_t *, int);
double wake_us(void *self);
int np_resolve(const char *, int, struct sockaddr_in *);
int np_nat_open(NpUdp *, const NpConfig *, NpTransport *);
void np_nat_close(NpUdp *);
void np_nat_tick(NpUdp *, uint32_t);
int np_nat_packet(NpUdp *, const struct sockaddr_in *, const uint8_t *, int);
void np_map_router(HANDLE stop, uint16_t port, volatile LONG *external);
