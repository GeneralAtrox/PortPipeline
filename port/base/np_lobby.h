/* The internet room list (a phangrade-lobby Worker): a host lists its room code, a guest browses and sends back its
 * return code for np_punch. No game traffic goes through it. Off, with no traffic, until np_lobby_set_url gets an
 * address. Every call only copies into a mailbox and returns; one worker thread does the HTTPS, so the game never
 * waits on the network. */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "netplay.h"
#ifdef __cplusplus
extern "C" {
#endif
#define NP_LOBBY_CODE 44         /* a PG2- room code with its NUL (np_nat.c) */
#define NP_LOBBY_ROOMS 32        /* the most rooms a browse lists, as np_discover */

typedef struct NpLobbyRoom {
    char id[17];                 /* for np_lobby_send_signal */
    char host[33];               /* the host's name, printable ASCII */
    char code[NP_LOBBY_CODE];    /* NpConfig.join takes it */
    int seats_used, seats_max, friends;
} NpLobbyRoom;

/* The live Phangrade lobby, so players never set anything. PHANGRADE_LOBBY_URL replaces it (a test Worker), and
 * "off" turns the lobby off. */
#define NP_LOBBY_DEFAULT_URL "https://phangrade-lobby.phangrade.workers.dev"
/* np_lobby_set_url with PHANGRADE_LOBBY_URL when it is set, else NP_LOBBY_DEFAULT_URL. */
int np_lobby_use_default(void);
/* "https://name.workers.dev" (plain http for 127.0.0.1 and localhost only). NULL or "": off, and everything is
 * dropped. 1 when the lobby is on; a repeat of the same address changes nothing. */
int np_lobby_set_url(const char *url);
/* List or update this copy's room. Safe every frame: sent on a change and every 10 s. group_key NULL or "" is a
 * public room; otherwise only guests with the same key see it. */
void np_lobby_announce(const char *game_id, const uint8_t mod_digest[NET_DIGEST], const char *host_name,
                       int seats_used, int seats_max, const char *pg_code, const char *group_key);
void np_lobby_leave(void);
void np_lobby_browse_start(const char *game_id, const uint8_t mod_digest[NET_DIGEST], const char *group_key);
void np_lobby_browse_stop(void);
/* The latest list, refreshed every 3 s. Refreshing pauses 10 s after the last poll. */
int np_lobby_browse_poll(NpLobbyRoom *out, int cap);
/* Guest: give the host this copy's return code (np_join_code). Repeats of one code go at most every 10 s. */
void np_lobby_send_signal(const char *room_id, const char *guest_code);
/* Host: 1 and a guest's return code for np_punch, at most one every 3 s; 0 when there is none. */
int np_lobby_poll_signal(char *out_code, size_t cap);
/* The last request's HTTP status, 0 before the first or when the lobby was not reached. */
int np_lobby_status(void);
/* At exit: up to ms for a pending leave to go out. */
void np_lobby_flush(uint32_t ms);
#ifdef __cplusplus
}
#endif
