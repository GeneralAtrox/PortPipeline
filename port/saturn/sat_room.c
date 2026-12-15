/* A title's own ONLINE screen keeps its room here: hosting and joining through netplay's native room (np_native_*), the
 * public list through np_match (the Phangrade lobby and LAN). The session itself is taken over by np_live_poll, which
 * sat_net.c already calls at every vertical blank, so the game plays on while a room waits.
 *
 * Nearest existing: the base's netplay_ui panel (ImGui); a Saturn title shows its own screen instead. */
#include <stdio.h>
#include <string.h>
#include "sat.h"
#include "sat_net.h"
#include "sat_room.h"
#include "netplay_ui.h"
#include "np_match.h"
#include "game_log.h"

static SatRoomView g_view;
static NpMatchRoom g_rooms[NP_MATCH_ROOMS];
static char g_game[32], g_tag[8], g_name[34], g_joined[17];
static uint8_t g_digest[NET_DIGEST];
static int g_delay, g_port;
static u32 g_frame;

static void upper(char *out, size_t cap, const char *in)
{
    size_t n = 0;
    for (; *in && n + 1 < cap; in++) {
        char c = *in >= 'a' && *in <= 'z' ? (char)(*in - 32) : *in;
        out[n++] = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '!' || c == '/' ? c : ' ';
    }
    out[n] = 0;
}

int sat_room_open(const char *game_id, const char *tag, int delay)
{
    const NpConfig *c = np_ui_config();
    memset(&g_view, 0, sizeof g_view);
    g_frame = 0, g_joined[0] = 0, g_name[0] = 0;
    if (!c) return 0;
    snprintf(g_game, sizeof g_game, "%s", game_id);
    snprintf(g_tag, sizeof g_tag, "%s", tag);
    np_match_digest(c, 1, g_digest);
    g_delay = delay, g_port = c->port;
    np_match_forget();
    char hex[2 * NET_DIGEST + 1];
    for (int i = 0; i < NET_DIGEST; i++) snprintf(hex + 2 * i, 3, "%02x", g_digest[i]);
    game_log_line("room: the %s online screen is open (build %s)", game_id, hex);
    return 1;
}

static void refresh(const NpNativeStatus *st)
{
    int n = np_match_rooms(g_game, g_digest, g_port, st->phase == NP_NATIVE_HOSTING ? st->code : NULL,
                           st->phase == NP_NATIVE_HOSTING ? st->address : NULL, g_rooms, NP_MATCH_ROOMS);
    /* A host cannot join while hosting, and a PC with several network adapters finds its own room on the LAN under
     * another address: only the public list then. */
    if (st->phase == NP_NATIVE_HOSTING) {
        int k = 0;
        for (int i = 0; i < n; i++)
            if (g_rooms[i].listed) g_rooms[k++] = g_rooms[i];
        n = k;
    }
    g_view.rooms = n < 0 ? 0 : n > SAT_ROOMS ? SAT_ROOMS : n;
    for (int i = 0; i < g_view.rooms; i++) {
        upper(g_view.room[i].name, sizeof g_view.room[i].name, g_rooms[i].name);
        g_view.room[i].used = g_rooms[i].used, g_view.room[i].max = g_rooms[i].max;
    }
}

void sat_room_host(void)
{
    np_match_name(g_tag, g_name, sizeof g_name);
    g_joined[0] = 0;
    if (np_native_host(g_port, g_delay, 1, 0)) game_log_line("room: hosting %s for %d", g_name, sat_net_players());
}

void sat_room_join(int index)
{
    if (index < 0 || index >= g_view.rooms) return;
    np_match_unlist();
    snprintf(g_joined, sizeof g_joined, "%s", g_rooms[index].id);
    if (g_rooms[index].max >= 2 && g_rooms[index].max <= SAT_MAX_SEATS) sat_net_set_players(g_rooms[index].max); /* the welcome checks the seat count */
    if (np_native_join(g_rooms[index].join, g_port, 0)) game_log_line("room: joining %s", g_rooms[index].name);
}

const SatRoomView *sat_room_tick(void)
{
    NpNativeStatus st;
    np_native_status(&st);
    int max = sat_net_players(), used = 0;
    for (uint32_t m = st.seats; m; m &= m - 1) used++;
    if (st.phase == NP_NATIVE_HOSTING) {
        char signal[96];
        if (np_match_host(g_game, g_digest, g_name, used ? used : 1, max, st.code, st.reach, signal, sizeof signal))
            np_native_punch(signal);
    } else if (st.phase == NP_NATIVE_JOINING && g_joined[0] && !st.linked && st.code[0])
        np_match_guest(g_joined, st.code);
    if (g_frame++ % 30u == 0) refresh(&st);
    g_view.phase = st.phase == NP_NATIVE_HOSTING ? SR_HOSTING : st.phase == NP_NATIVE_JOINING ? SR_JOINING
                 : st.phase == NP_NATIVE_OFF ? SR_IDLE : SR_STARTING;
    g_view.used = used ? used : 1, g_view.max = max;
    upper(g_view.host, sizeof g_view.host, st.phase == NP_NATIVE_HOSTING ? g_name : "");
    upper(g_view.notice, sizeof g_view.notice, st.notice);
    return &g_view;
}

int sat_room_start(void)
{
    NpNativeStatus st;
    np_native_status(&st);
    if (st.phase != NP_NATIVE_HOSTING || !(st.seats & ~1u)) return 0;
    np_match_unlist();
    np_match_close();
    np_native_start();
    game_log_line("room: the host starts %s", g_name);
    return 1;
}

void sat_room_close(void)
{
    np_native_leave();
    np_match_unlist();
    np_match_close();
    game_log_line("room: the online screen is closed");
}
