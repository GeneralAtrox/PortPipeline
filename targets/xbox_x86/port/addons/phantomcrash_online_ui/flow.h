/* What the buttons do on each screen. Input is offline only; each step returns the disc sound it makes. */
enum { PCO_VISIBLE = 6 };

static int pco_players(uint32_t seats)
{
    int n = 0;
    for (int i = 0; i < 8; i++) n += (int)(seats >> i & 1u);
    return n;
}

static void pco_goto(int screen)
{
    pco.screen = screen;
    pco.row = pco.scroll = pco.ready = pco.seats = 0;
    pco.opened_at = GetTickCount64();
    pg_native_text(screen == PCO_KEYS);
}

static void pco_close(void)
{
    pco_goto(PCO_CLOSED);
    pco_rooms_close();
    pco_net.announced = 0;
    xbp_local.modal = 0;
}

static void pco_settings(void)
{
    pco.delay = port_setting_get_int("game.pc_net_delay", 3);
    pco.pad = port_setting_get_int("game.pc_net_pad", 0);
    pco.port = port_setting_get_int("game.pc_net_port", 27840);
    pco.visibility = PCO_PUBLIC; /* every room is public: no friends rooms, no codes in these screens */
    if (!port_setting_get_str("game.pc_net_lobby", pco.lobby, sizeof pco.lobby))
        snprintf(pco.lobby, sizeof pco.lobby, "%s", PCO_LOBBY_URL);
    if (pco.delay < 0 || pco.delay > 12) pco.delay = 3;
    if (pco.pad < 0 || pco.pad >= HOST_GAME_PADS) pco.pad = 0;
    if (pco.port < 1024 || pco.port > 65534) pco.port = 27840;
    pco.friends[0] = 0;
    if (!port_setting_get_str("game.pc_net_name", pco.name, sizeof pco.name) || !pco.name[0]) {
        /* never the computer's or the user's name: it is shown to strangers */
        snprintf(pco.name, sizeof pco.name, "PILOT-%04X", (unsigned)(GetTickCount64() ^ GetCurrentProcessId()) & 0xffffu);
        port_setting_set_str("game.pc_net_name", pco.name);
    }
}

static u32 pco_say(const char *text, int back)
{
    snprintf(pco.message, sizeof pco.message, "%s", text);
    pco_goto(PCO_MESSAGE);
    pco.back = back;
    return PCO_SFX_WINDOW;
}

static u32 pco_fail(void)
{
    NpNativeStatus st;
    np_native_status(&st);
    np_native_leave();
    np_lobby_leave();
    return pco_say(st.notice[0] ? st.notice : "Online play is not available here.", PCO_BROWSE);
}

static u32 pco_join(const char *to, const char *lobby_id)
{
    char code[sizeof pco.join_to];
    snprintf(code, sizeof code, "%s", to);
    snprintf(pco.join_id, sizeof pco.join_id, "%s", lobby_id);
    memcpy(pco.join_to, code, sizeof pco.join_to);
    if (!np_native_join(pco.join_to, pco.port, pco.pad)) return pco_fail();
    pco_goto(PCO_LOBBY);
    return PCO_SFX_SLIDE;
}

static u32 pco_host(void)
{
    pco.visibility = PCO_PUBLIC;
    if (!np_native_host(pco.port, pco.delay, pco.visibility != PCO_LAN, pco.pad)) return pco_fail();
    pco.join_to[0] = 0;
    pco_goto(PCO_LOBBY);
    return PCO_SFX_SLIDE;
}

static int pco_list_move(u32 pressed, int count, u32 *sfx)
{
    if (pressed & HOST_PAD_UP) pco.row = (pco.row + count - 1) % count, *sfx = PCO_SFX_CURSOR;
    if (pressed & HOST_PAD_DOWN) pco.row = (pco.row + 1) % count, *sfx = PCO_SFX_CURSOR;
    if (pco.row >= count) pco.row = count - 1;
    return (pressed & (HOST_PAD_A | HOST_PAD_START)) ? pco.row : -1;
}

/* Rows: HOST ROOM, the open rooms (internet lobby and LAN in one list), EXIT. */
static u32 pco_browse_step(u32 pressed)
{
    u32 sfx = 0;
    pco_rooms_follow(&pco.row);
    int rooms = pco_net.count, count = PCO_ACTIONS + rooms + 1;
    if (pressed & (HOST_PAD_LEFT | HOST_PAD_RIGHT)) {
        pco.row = pco.row < PCO_ACTIONS && rooms ? PCO_ACTIONS : 0; /* between host room and the rooms */
        sfx = PCO_SFX_PAGE;
    }
    int chosen = pco_list_move(pressed, count, &sfx);
    int at = pco.row - PCO_ACTIONS;
    if (at >= 0 && at < rooms) {
        if (at < pco.scroll) pco.scroll = at;
        if (at >= pco.scroll + PCO_VISIBLE) pco.scroll = at - PCO_VISIBLE + 1;
    }
    if (pco.scroll > rooms - PCO_VISIBLE) pco.scroll = rooms > PCO_VISIBLE ? rooms - PCO_VISIBLE : 0;
    if ((pressed & HOST_PAD_B) || chosen == count - 1) {
        pco_close();
        return PCO_SFX_CANCEL;
    }
    if (chosen == 0) return pco_host(); /* always public */
    if (chosen >= PCO_ACTIONS) {
        const PcoRoom *r = &pco_net.room[chosen - PCO_ACTIONS];
        if (r->max && r->used >= r->max) return PCO_SFX_CANCEL;
        return pco_join(r->join, r->id);
    }
    return sfx;
}

static u32 pco_room_leave(int to)
{
    np_native_leave();
    np_lobby_leave();
    pco_net.announced = 0;
    pco_goto(to);
    return PCO_SFX_CANCEL;
}

static u32 pco_lobby_step(u32 pressed)
{
    NpNativeStatus st;
    np_native_status(&st);
    int guest = pco.join_to[0] != 0;
    if (st.phase == NP_NATIVE_OFF && st.notice[0]) return pco_fail();
    if (st.phase == NP_NATIVE_OFF || st.phase == NP_NATIVE_LIVE) {
        np_lobby_leave(), pco_close(); /* started, or the shared Online panel took the room over */
        return 0;
    }
    int players = guest ? pco_players(st.seats) : pco_players(st.seats | 1u);
    u32 sfx = players > pco.seats && pco.seats ? PCO_SFX_SLIDE : 0;
    pco.seats = players;
    if (!guest) pco_host_listing(&st, players);
    else if (pco.join_id[0] && st.code[0] && !st.linked) np_lobby_send_signal(pco.join_id, st.code);
    if (pco.ready) {
        if (pressed & (HOST_PAD_LEFT | HOST_PAD_RIGHT)) pco.yes = !pco.yes, sfx = PCO_SFX_ADJUST;
        if (pressed & HOST_PAD_B) pco.ready = 0, sfx = PCO_SFX_ADJUST;
        if (pressed & (HOST_PAD_A | HOST_PAD_START)) {
            pco.ready = 0;
            if (pco.yes) np_native_start(), np_lobby_leave(), pco_net.announced = 0;
            sfx = PCO_SFX_CONFIRM;
        }
        return sfx;
    }
    if (pressed & HOST_PAD_B) return pco_room_leave(PCO_BROWSE);
    if (!guest && st.phase == NP_NATIVE_HOSTING && (pressed & (HOST_PAD_A | HOST_PAD_START))) {
        pco.ready = pco.yes = 1; /* the host starts with whoever is in */
        return PCO_SFX_WINDOW;
    }
    return sfx;
}

static u32 pco_step(u32 pressed)
{
    if (pco.screen == PCO_BROWSE) return pco_browse_step(pressed);
    if (pco.screen == PCO_LOBBY) return pco_lobby_step(pressed);
    if (!(pressed & (HOST_PAD_A | HOST_PAD_B | HOST_PAD_START))) return 0;
    if (pco.back == PCO_CLOSED) pco_close();
    else pco_goto(pco.back);
    return PCO_SFX_CONFIRM;
}

/* One offline tick: what the guest is to get, and the pad as the game is to see it. */
static PcoTape pco_menu_input(HostPad *pad)
{
    PcoTape t = {0};
    pco.online = pco.entering = 0;
    t.row = np_live_available() || np_ui_menu_shot();
    u32 keys = pad->buttons;
    if (pad->x < -64) keys |= HOST_PAD_LEFT;
    if (pad->x > 64) keys |= HOST_PAD_RIGHT;
    if (pad->y < -64) keys |= HOST_PAD_UP;
    if (pad->y > 64) keys |= HOST_PAD_DOWN;
    u32 pressed = keys & ~pco.held;
    pco.held = keys;
    pco.consumed &= keys;
    int was_open = pco.screen != PCO_CLOSED;
    if (was_open) t.sfx = pco_step(pressed);
    else if (t.row && pco_menu_up()) {
        NpNativeStatus st;
        np_native_status(&st);
        if (st.notice[0]) { /* why the last match ended */
            t.sfx = pco_say(st.notice, PCO_CLOSED);
            np_native_leave();
        } else if ((pressed & (HOST_PAD_A | HOST_PAD_START)) && pco_cursor() == 3u) {
            pco_settings();
            pco_goto(PCO_BROWSE);
            t.sfx = PCO_SFX_SLIDE;
        }
    }
    if (was_open || pco.screen != PCO_CLOSED) pco.consumed |= keys; /* held keys stay ours until released */
    if (pco.screen != PCO_CLOSED) {
        pad->buttons = 0, pad->l = pad->r = 0, pad->x = pad->y = 0;
        t.hold = 1;
    }
    pad->buttons &= ~pco.consumed;
    if (pco.consumed & PCO_DIRS) pad->x = pad->y = 0;
    xbp_local.modal = pco.screen != PCO_CLOSED;
    return t;
}
