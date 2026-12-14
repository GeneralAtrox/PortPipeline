#pragma once
#include <stdint.h>
/* Endpoints use network byte order. Code payload is two IPv4/UDP tuples
 * followed by the opaque room nonce. */
typedef struct NpAddress { uint32_t ip; uint16_t port; } NpAddress;
typedef struct NpCode { NpAddress wan, lan; uint64_t nonce; } NpCode;
int np_code_encode(const NpCode *, char *, int);
int np_code_decode(const char *, NpCode *);
void np_stun_request(uint8_t packet[20]);
int np_stun_reply(const uint8_t *, int, const uint8_t request[20], NpAddress *);
void np_pmp_request(uint8_t packet[12], uint16_t local, uint16_t external, uint32_t seconds);
int np_pmp_reply(const uint8_t *, int, uint16_t local, uint16_t *external);
int np_igd_action(char *, int, const char *service, const char *local, unsigned port, int add);
int np_igd_service(const char *, char *service, char *path);
