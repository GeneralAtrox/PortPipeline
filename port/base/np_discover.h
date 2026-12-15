#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct NpDiscovery NpDiscovery;
typedef struct NpRoom {
    uint64_t nonce;
    char address[32], game[64], lan[32]; /* lan: the host's address as its join code has it ("" from older hosts) */
    uint32_t seen;
} NpRoom;
NpDiscovery *np_discover_open(int port, int hosting);
void *np_discover_event(NpDiscovery *d);
int np_discover_poll(NpDiscovery *d, NpRoom *rooms, int count);
void np_discover_close(NpDiscovery *d);
int np_preferred_address(char *out, int cap);
#ifdef __cplusplus
}
#endif
