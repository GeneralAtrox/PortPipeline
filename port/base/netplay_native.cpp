/* A room run by a title's own menu (netplay_ui.h). It is held here, answering joiners while the game plays on
 * offline, then handed to np_live_poll. Nearest existing: netplay_ui.cpp - its panel starts the game at once, and it
 * is at the line limit. */
#include <windows.h>
#include <cstdio>
#include "netplay_ui.h"
#include "np_discover.h"
#include "host.h"

namespace {
enum { CONNECT_MS = 90000, LOBBY_MS = 30 * 60 * 1000, SETTLE_MS = 1500 };
NpSession *room;
bool guest, linked;
int pad, phase;
ULONGLONG start_at;
char notice[180], address[48], join_to[128];

void drop()
{
    if (!room) return;
    np_leave(room, 150);
    np_close(room, 0);
    room = nullptr;
    phase = NP_NATIVE_OFF;
    host_online_match(0, nullptr);
}

int hold(const char *to, int port, int delay, int internet, int controller)
{
    np_native_leave();
    if (!np_live_available() || np_ui_playing() || np_ui_connecting()) return 0;
    room = np_ui_start(to, port, delay, internet);
    if (!room) {
        if (to) std::snprintf(notice, sizeof notice, "Could not reach that address or code.");
        else std::snprintf(notice, sizeof notice, "Could not open UDP port %d.", port);
        return 0;
    }
    np_mark_live(nullptr); /* the game is still offline: its saves and settings stay as they were */
    guest = to != nullptr, linked = false, pad = controller, start_at = 0;
    phase = guest ? NP_NATIVE_JOINING : NP_NATIVE_HOSTING;
    host_online_match(!guest, guest ? "joining" : "hosting");
    return 1;
}
}

extern "C" void np_native_fail(const char *why)
{
    std::snprintf(notice, sizeof notice, "%s", why); /* before drop(): why may live in the room */
    drop();
}

extern "C" int np_native_host(int port, int delay, int internet, int controller)
{
    if (!hold(nullptr, port, delay, internet, controller)) return 0;
    char ip[32]{};
    if (!np_preferred_address(ip, sizeof ip)) std::snprintf(ip, sizeof ip, "127.0.0.1");
    std::snprintf(address, sizeof address, "%s:%d", ip, port);
    return 1;
}

extern "C" int np_native_join(const char *to, int port, int controller)
{
    if (!to || !*to) return 0;
    std::snprintf(join_to, sizeof join_to, "%s", to);
    *address = 0;
    return hold(join_to, port, 3, 1, controller); /* the delay is the host's */
}

extern "C" int np_native_hold()
{
    if (!room) return 0;
    np_service(room); /* publishes a host's and a guest's link figures */
    if (guest) {
        NpTelemetry t;
        np_telemetry(room, &t);
        if (t.peers) linked = true;
        int r = np_join(room, t.peers ? LOBBY_MS : CONNECT_MS);
        if (r == NP_WAIT) return 1;
        if (r != NP_GO) {
            np_native_fail(linked && np_end(room) == NP_END_NO_HOST ? "The host closed the room."
                                                                   : np_end_text(np_end(room)));
            return 0;
        }
    } else {
        if (np_end(room)) {
            np_native_fail(np_end_text(np_end(room)));
            return 0;
        }
        if (!start_at || GetTickCount64() < start_at) return 1;
    }
    np_mark_live(room);
    if (!guest && np_portable(room)) np_set_setup(room, nullptr, 0);
    np_ui_adopt(room, pad);
    room = nullptr;
    phase = NP_NATIVE_LIVE;
    host_online_match(!guest, guest ? "in a room" : "hosting");
    return 0;
}

extern "C" int np_native_holding() { return room != nullptr; }

extern "C" void np_native_start()
{
    if (!room || guest || start_at) return;
    /* Joiners get the setup now, a moment to answer before tick 1. A portable session has no state to give them until
     * it runs and reaches its first checkpoint, so its setup waits for that (np_native_hold): sent now, the state
     * cannot be packed and every guest in the room is refused. */
    if (!np_portable(room)) np_set_setup(room, nullptr, 0);
    start_at = GetTickCount64() + SETTLE_MS;
    phase = NP_NATIVE_STARTING;
}

extern "C" void np_native_leave()
{
    drop();
    *notice = 0;
}

extern "C" int np_native_punch(const char *guest_code)
{
    return room && !guest ? np_punch(room, guest_code) : 0;
}

extern "C" void np_native_rtts(uint32_t ms[NP_MAX_PLAYERS])
{
    if (room) np_lobby_rtts(room, ms);
    else for (int i = 0; i < NP_MAX_PLAYERS; ++i) ms[i] = 0;
}

extern "C" void np_native_status(NpNativeStatus *out)
{
    *out = {};
    out->seat = -1;
    std::snprintf(out->notice, sizeof out->notice, "%s", notice);
    NpSession *s = room ? room : np_ui_playing() ? np_current() : nullptr;
    if (!s) return;
    NpTelemetry t;
    np_telemetry(s, &t);
    out->phase = room ? phase : NP_NATIVE_LIVE;
    out->linked = linked;
    out->rtt_ms = t.rtt_ms;
    out->reach = np_join_code(s, out->code, sizeof out->code);
    std::snprintf(out->address, sizeof out->address, "%s", address);
    if (!room) out->seats = np_players_in(s), out->seat = np_slot(s);
    else {
        out->seats = np_lobby_seats(s);
        if (!guest) out->seat = 0;
        else if (out->seats) out->seat = np_slot(s);
    }
}
