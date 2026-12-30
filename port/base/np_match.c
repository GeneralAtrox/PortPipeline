/* np_match.h: the lobby and LAN discovery behind a title's own Quick Match, Room Browser and Host Game. */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "console.h"
#include "np_match.h"
#include "np_lobby.h"
#include "np_discover.h"
#include "np_nat.h"
#pragma comment(lib, "bcrypt.lib")

enum { TRIED = 12 };
static NpDiscovery *scan;
static int lan_port_open, lobby_on = -1, browsing, listed_now;
static char tried[TRIED][96];
static int tries;

static int lobby(void)
{
    if (lobby_on < 0) lobby_on = np_lobby_use_default();
    return lobby_on;
}

void np_match_digest(const NpConfig *c, int with_mods, uint8_t out[NET_DIGEST])
{
    uint8_t all[3 * NET_DIGEST];
    memcpy(all, c->digest, NET_DIGEST);
    int valid = np_code_digest(c, all + NET_DIGEST);
    memcpy(all + 2 * NET_DIGEST, c->mod_digest, NET_DIGEST);
    ULONG size = with_mods ? sizeof all : 2 * NET_DIGEST;
    if (!valid || !BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, NULL, 0, all, size, out, NET_DIGEST)))
        memset(out, 0, NET_DIGEST); /* np_start refuses a failed simulation hash */
}

static void code_lan(const char *code, char *out, size_t cap)
{
    NpCode c;
    out[0] = 0;
    if (!np_code_decode(code, &c)) return;
    const uint8_t *ip = (const uint8_t *)&c.lan.ip, *port = (const uint8_t *)&c.lan.port;
    snprintf(out, cap, "%u.%u.%u.%u:%u", ip[0], ip[1], ip[2], ip[3], (unsigned)port[0] << 8 | port[1]);
}

/* The lobby's room (its code's LAN address) and LAN discovery's (the reply's sender) name one host when an address
 * matches: the reply's sender or the host's own address it sends, which is the code's (Phantom Crash listed a room
 * hosted on this LAN twice). One room per computer answers discovery: its port is fixed. */
static int same_room(const NpMatchRoom *r, const NpRoom *lan)
{
    return r->lan[0] && (!strcmp(r->lan, lan->address) || (lan->lan[0] && !strcmp(r->lan, lan->lan)));
}

static int order(const void *a, const void *b)
{
    const NpMatchRoom *x = a, *y = b;
    int full_x = x->max && x->used >= x->max, full_y = y->max && y->used >= y->max;
    if (full_x != full_y) return full_x - full_y;
    if (x->listed != y->listed) return y->listed - x->listed;
    return strcmp(x->name, y->name);
}

int np_match_rooms(const char *game_id, const uint8_t digest[NET_DIGEST], int lan_port, const char *self_code,
                   const char *self_lan, NpMatchRoom *out, int cap)
{
    static NpLobbyRoom listed[NP_LOBBY_ROOMS];
    static NpRoom near_rooms[NP_MATCH_ROOMS];
    int count = 0;
    if (lobby()) np_lobby_browse_start(game_id, digest, NULL), browsing = 1;
    if (scan && lan_port_open != lan_port) np_discover_close(scan), scan = NULL;
    if (!scan) scan = np_discover_open(lan_port, 0), lan_port_open = lan_port;
    int found = browsing ? np_lobby_browse_poll(listed, NP_LOBBY_ROOMS) : 0;
    if (browsing && np_lobby_status()) listed_now = 1;
    for (int i = 0; i < found && count < cap; i++) {
        if (self_code && !strcmp(listed[i].code, self_code)) continue;
        NpMatchRoom *r = &out[count++];
        memset(r, 0, sizeof *r);
        snprintf(r->name, sizeof r->name, "%s", listed[i].host);
        snprintf(r->join, sizeof r->join, "%s", listed[i].code);
        snprintf(r->id, sizeof r->id, "%s", listed[i].id);
        code_lan(r->join, r->lan, sizeof r->lan);
        r->used = listed[i].seats_used, r->max = listed[i].seats_max, r->listed = 1;
    }
    found = scan ? np_discover_poll(scan, near_rooms, NP_MATCH_ROOMS) : 0;
    for (int i = 0; i < found && count < cap; i++) {
        int known = 0;
        if (strcmp(near_rooms[i].game, port_console.game ? port_console.game : "")) continue;
        if (self_lan && (!strcmp(near_rooms[i].address, self_lan) || !strcmp(near_rooms[i].lan, self_lan))) continue;
        for (int k = 0; k < count; k++) known |= same_room(&out[k], &near_rooms[i]);
        if (known) continue;
        NpMatchRoom *r = &out[count++];
        memset(r, 0, sizeof *r);
        r->nonce = near_rooms[i].nonce;
        snprintf(r->name, sizeof r->name, "LAN ROOM %d", i + 1);
        snprintf(r->join, sizeof r->join, "%s", near_rooms[i].address);
        snprintf(r->lan, sizeof r->lan, "%s", near_rooms[i].address);
    }
    qsort(out, (size_t)count, sizeof *out, order);
    return count;
}

void np_match_close(void)
{
    if (browsing) np_lobby_browse_stop();
    if (scan) np_discover_close(scan);
    scan = NULL;
    browsing = listed_now = 0;
}

int np_match_lobby_answered(void) { return listed_now; }

static int was_tried(const char *join)
{
    for (int i = 0; i < tries; i++)
        if (!strcmp(tried[i], join)) return 1;
    return 0;
}

void np_match_tried(const char *join)
{
    if (join && *join && !was_tried(join) && tries < TRIED) snprintf(tried[tries++], sizeof tried[0], "%s", join);
}

void np_match_forget(void) { tries = 0; }

const NpMatchRoom *np_match_pick(const NpMatchRoom *rooms, int count)
{
    for (int i = 0; i < count; i++)
        if ((!rooms[i].max || rooms[i].used < rooms[i].max) && !was_tried(rooms[i].join)) return &rooms[i];
    return NULL;
}

int np_match_host(const char *game_id, const uint8_t digest[NET_DIGEST], const char *host_name, int used, int max,
                  const char *code, int reach, char *signal, size_t cap)
{
    if (!lobby() || reach != 2 || !code || !*code) return 0;
    np_lobby_announce(game_id, digest, host_name, used, max, code, NULL);
    return np_lobby_poll_signal(signal, cap);
}

void np_match_guest(const char *room_id, const char *return_code)
{
    if (lobby() && room_id && *room_id && return_code && *return_code) np_lobby_send_signal(room_id, return_code);
}

void np_match_unlist(void) { np_lobby_leave(); }

void np_match_name(const char *prefix, char *out, size_t cap)
{
    snprintf(out, cap, "%s-%04X", prefix, (unsigned)(GetTickCount64() ^ GetCurrentProcessId()) & 0xffffu);
}
