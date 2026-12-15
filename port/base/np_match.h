/* Matchmaking for a title's own online menus: one room list from the internet lobby (np_lobby, the live Phangrade
 * lobby built in) and LAN discovery, quick match's pick, and a host's public listing. No code is ever shown: a room
 * is joined from the list, by the code the list carries. Every room is public. Game thread only. */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "netplay.h"
#ifdef __cplusplus
extern "C" {
#endif
enum { NP_MATCH_ROOMS = 32 };

typedef struct NpMatchRoom {
    char name[34], join[96], id[17], lan[32]; /* join: for np_live_join or np_native_join; id: "" for a LAN room */
    int used, max, listed;                    /* max 0: seats not known (LAN); listed: found on the lobby */
    uint64_t nonce; /* Same LAN room across replies from different adapters. */
} NpMatchRoom;

/* The lobby lists rooms under one digest. This mixes the game's and its code's digests, and the add-ons' too
 * when with_mods: rooms it lists then refuse no join for a version difference. */
void np_match_digest(const NpConfig *c, int with_mods, uint8_t out[NET_DIGEST]);
/* Starts the finders on the first call, then fills out with the rooms found so far, best first: free seats, then
 * found on the lobby, then by name. self_code and self_lan (either NULL) leave a host's own room out. */
int np_match_rooms(const char *game_id, const uint8_t digest[NET_DIGEST], int lan_port, const char *self_code,
                   const char *self_lan, NpMatchRoom *out, int cap);
void np_match_close(void);                        /* stops browsing and LAN discovery */
int np_match_lobby_answered(void);                /* the lobby has answered at least once since np_match_rooms began */
void np_match_tried(const char *join);            /* quick match will not pick this room again */
void np_match_forget(void);                       /* clears what np_match_tried kept */
const NpMatchRoom *np_match_pick(const NpMatchRoom *rooms, int count); /* the best free room not tried, or NULL */
/* Host, each tick while the room waits for players: lists it once it can be reached from outside (reach 2, as
 * np_join_code says), and gives 1 with a guest's return code for np_punch. */
int np_match_host(const char *game_id, const uint8_t digest[NET_DIGEST], const char *host_name, int used, int max,
                  const char *code, int reach, char *signal, size_t cap);
void np_match_guest(const char *room_id, const char *return_code); /* guest, until its host answers */
void np_match_unlist(void);                                         /* the host's room leaves the lobby */
void np_match_name(const char *prefix, char *out, size_t cap); /* "COP-1A2B": never a computer or user name */
#ifdef __cplusplus
}
#endif
