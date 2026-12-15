/* The hub shows room status. The shared overlay owns live leave and join. */
#include <stdio.h>
#include <string.h>
#define SAT_NET_INTERNAL
#include "sat.h"
#include "sat_sys.h"
#include "sat_game.h"
#include "sat_net.h"
#include "game_log.h"
#include "host.h"
#include "netplay_ui.h"

enum { NOTICE = 300 }; /* frames a notice shows; the game's one against one */
enum { N_NONE, N_JOINED, N_LEFT, N_REFUSED };
static char g_addr[64];
static int g_port2, g_notice, g_drawn;
static u32 g_until, g_frame, g_refused; /* g_refused: the frame a refusal shows until (the host's copy only) */
static u32 g_held;                      /* frames this player has held netplay "leave"'s buttons */

/* the address to give out, in the small type: capitals, and a space for the ':' it has no letter for */
void sat_online_begin(const char *addr)
{
    snprintf(g_addr, sizeof g_addr, "%s", addr && *addr && !strchr(addr, ' ') ? addr : "UNKNOWN");
    for (char *p = g_addr; *p; p++) *p = *p >= 'a' && *p <= 'z' ? (char)(*p - 32) : *p == ':' ? ' ' : *p;
}
int sat_online_host(void) { return sat_net.on && sat_net.host; }
const char *sat_online_addr(void) { return sat_online_host() ? g_addr : ""; } /* the team screens' address, hosting */

static void say(int what, u32 f)
{
    static const char *const k_log[] = {"", "player 2 joined", "player 2 left", "a player with another version was turned away"};
    if (what == N_REFUSED) g_refused = f + NOTICE;
    else g_notice = what, g_until = f + NOTICE;
    game_log_line("online: notice at frame %u: %s", f, k_log[what]);
}

/* after each frame's pads are decided (sat_net.c): a join or a leave, the same frame on both copies */
void sat_online_frame(u32 f, int port2)
{
    g_frame = f;
    if (sat_net_players() > 2) return;
    if (port2 != g_port2) g_port2 = port2, say(port2 ? N_JOINED : N_LEFT, f);
}

static const char *notice(void)
{
    if (!g_notice || g_frame >= g_until) return NULL;
    return g_notice == N_LEFT ? "PLAYER 2 LEFT" : sat_net.host ? "PLAYER 2 JOINED" : "JOINED AS PLAYER 2";
}

#if defined(SAT_NET_SHOW) && defined(SAT_MENUS)
static const u32 V[] = SAT_NET_SHOW; /* the fight's frame call; status x, y, width; notice x, y, width */

/* the hub's draw (sat_menus.c), the hub's line under its items at (x, y); on 0 the hub ends: the status lines go */
void sat_online_hub(u32 x, u32 y, int on)
{
    char a[40], b[40];
    if (!sat_net.s || sat_net_silent()) return;
    const char *n = sat_net.host && g_frame < g_refused ? "REFUSED ANOTHER VERSION" : notice();
    u32 mask = sat_net.host ? np_players_in(sat_net.s) : 1u;
    int open = sat_net_players();
    while (mask) open--, mask &= mask - 1;
    if (!on) {
        sat_menu_line(V[1], V[2], "", V[3], ~0u), sat_menu_line(V[1], V[2] + 1u, "", V[3], ~0u);
        return;
    }
    sat_menu_line(x, y, sat_net.live && !SAT_G(online_screen) ? "ROOM STATUS" : sat_net.host ? "STOP HOSTING" : "HOSTED GAME", 12, ~0u);
    if (sat_net.host) {
        snprintf(a, sizeof a, "HOSTING  %d OPEN SPACE%s", open, open == 1 ? "" : "S");
        snprintf(b, sizeof b, "ADDRESS %s", g_addr);
    } else {
        snprintf(a, sizeof a, "ONLINE AS PLAYER %d", np_slot(sat_net.s)+1);
        snprintf(b, sizeof b, "HOST %s", g_addr);
    }
    if (SAT_G(online_screen)) b[0] = 0; /* the title's own screen: no address is shown */
    sat_menu_line(V[1], V[2], n ? n : a, V[3], ~0u), sat_menu_line(V[1], V[2] + 1u, b, V[3], ~0u);
}

/* a call returned (sat_menus.c): after the fight's frame, a join or leave notice on its line, spaces once it is over */
void sat_online_call(u32 fn)
{
    const char *n = notice();
    if (fn != V[0] || (!n && !g_drawn)) return;
    sat_menu_line(V[4], V[5], n ? n : "", V[6], ~0u), g_drawn = n != NULL;
}
#else
void sat_online_hub(u32 x, u32 y, int on) { (void)x, (void)y, (void)on; }
void sat_online_call(u32 fn) { (void)fn; }
#endif

/* this player leaves: the other copy is told and has it (np_leave), then this one goes back to its own game, saying why */
static void leave(const char *how)
{
    game_log_line("online: %s: %s leaves the game%s", how, sat_net.host ? "the host" : "player 2", sat_net.host && g_port2 ? "; player 2 is told" : "");
    np_leave(sat_net.s, 2000);
    sat_game_lobby_back(sat_net.host && !strcmp(how, "STOP HOSTING") ? "stopped" : "left");
    port_exit(sat_net.host ? "online: hosting stopped" : "online: player 2 left", 0);
    for (;;) pace_wait_us(1000000); /* another thread is ending the run */
}

/* sat_net.c: at each frame, this player's pad. A goodbye from the other copy, a player gone and a caller turned away come
 * through the framework (sat_net.c's np_tick and event) */
void sat_online_watch(u32 f, u32 pad)
{
#ifdef SAT_NET_LEAVE
    static const u32 L[] = SAT_NET_LEAVE; /* the buttons, the frames they are held */
    if (pad != SAT_NET_NO_PAD && (g_held = (pad & L[0]) == L[0] ? g_held + 1u : 0u) == L[1]) {
        game_log_line("online: frame %u: the leave buttons held %u frames", f, L[1]);
        leave("the leave buttons");
    }
#else
    (void)f, (void)pad;
#endif
}

/* the hub's line under its items was chosen (sat_menus.c): STOP HOSTING on the host's copy */
void sat_online_choose(void)
{
    if (sat_net.live) {
        if (sat_net.host && !sat_net_silent()) { if (SAT_G(online_screen)) np_live_leave(); else np_ui_request(0); }
        return;
    }
    if (!sat_net.host) {
        game_log_line("online: HOSTED GAME: the host's line; nothing on player 2's copy");
        return;
    }
    leave("STOP HOSTING");
}

/* sat_lobby.c, the host's copy: a caller with another version of the game was turned away (its status line says so) */
void sat_online_refused(void) { say(N_REFUSED, g_frame); }
