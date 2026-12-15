/* The screens: one Online screen with Host Room over the open rooms (internet lobby and LAN in one list, refreshed
 * live, joined in one press), the room with its four seats, and messages. A hosted room is always public, holds four,
 * and its host starts it with whoever is in. No code is ever shown or typed. Input is offline only; drawing also
 * shows the online entry card. */
enum { HOU_HOST_Y = 120, HOU_LIST_Y = 190, HOU_ROW_H = 36, HOU_SHOWN = 5, HOU_PROMPT_Y = 384 };
static const int hou_prompt_x[] = {76, 168, 308, 474, 572}; /* four prompts and the panel's edge */

static void hou_goto(int screen)
{
    hou.screen = screen;
    hou.row = hou.top = 0;
    hou.on[0] = 0;
    pg_native_text(0);
    if (screen != HOU_ONLINE) np_match_close(), hou.room_count = 0;
}

static void hou_close(void)
{
    hou_goto(HOU_CLOSED);
    hou.focused = hou.button = 0;
    hou.consumed = 0;
    xbp_local.modal = 0;
}

static void hou_settings(void)
{
    hou.delay = port_setting_get_int("game.hitz_net_delay", 3);
    hou.pad = port_setting_get_int("game.hitz_net_pad", 0);
    hou.port = port_setting_get_int("game.hitz_net_port", 27840);
    if (hou.delay < 0 || hou.delay > 12) hou.delay = 3;
    if (hou.pad < 0 || hou.pad >= HOST_GAME_PADS) hou.pad = 0;
    if (hou.port < 1024 || hou.port > 65534) hou.port = 27840;
    if (!hou.name[0]) np_match_name("HITZ", hou.name, sizeof hou.name);
}

static void hou_digest(u8 out[NET_DIGEST]) { np_match_digest(np_ui_config(), 1, out); }

static void hou_gather(void)
{
    u8 digest[NET_DIGEST];
    hou_digest(digest);
    hou.room_count = np_match_rooms(HOU_GAME_ID, digest, hou.port, NULL, NULL, hou.rooms, NP_MATCH_ROOMS);
}

static void hou_unlist(void)
{
    if (hou.listed) np_match_unlist();
    hou.listed = 0;
}

/* The room failed or could not be made: say why. */
static u32 hou_fail(void)
{
    NpNativeStatus st;
    np_native_status(&st);
    snprintf(hou.message, sizeof hou.message, "%s", st.notice[0] ? st.notice : "Online play is not available here.");
    np_native_leave();
    hou_unlist();
    hou_goto(HOU_MESSAGE);
    return HOU_SFX_ERROR;
}

static u32 hou_join(const NpMatchRoom *r)
{
    snprintf(hou.join_to, sizeof hou.join_to, "%s", r->join);
    snprintf(hou.join_id, sizeof hou.join_id, "%s", r->id);
    if (!np_native_join(hou.join_to, hou.port, hou.pad)) return hou_fail();
    hou_goto(HOU_LOBBY);
    return HOU_SFX_OPEN;
}

static u32 hou_host(void)
{
    hou.join_to[0] = hou.join_id[0] = 0;
    if (!np_native_host(hou.port, hou.delay, 1, hou.pad)) return hou_fail(); /* always public */
    hou_goto(HOU_LOBBY);
    return HOU_SFX_OPEN;
}

static int hou_back(u32 pressed, const PgNativeMouse *m) { return (pressed & HOST_PAD_B) || (m->pressed & 2); }

static int hou_prompt_at(const PgNativeMouse *m)
{
    if (!(m->pressed & 1) || m->y < HOU_PROMPT_Y - 4 || m->y >= HOU_PROMPT_Y + 26) return -1;
    for (int i = 0; i < 4; i++)
        if (m->x >= hou_prompt_x[i] && m->x < hou_prompt_x[i + 1]) return i;
    return -1;
}

/* Row 0 is host room, then the rooms. The list re-orders as answers arrive: the highlight stays on its room. */
static u32 hou_online_step(u32 pressed, const PgNativeMouse *m)
{
    u32 sfx = 0;
    hou_gather();
    for (int i = 0; hou.on[0] && i < hou.room_count; i++)
        if (!strcmp(hou.rooms[i].join, hou.on)) hou.row = i + 1;
    int count = 1 + hou.room_count;
    if (hou.row >= count) hou.row = count - 1;
    if (pressed & HOST_PAD_UP) hou.row = (hou.row + count - 1) % count, sfx = HOU_SFX_UP;
    if (pressed & HOST_PAD_DOWN) hou.row = (hou.row + 1) % count, sfx = HOU_SFX_DOWN;
    int over = -1;
    if (m->x >= 100 && m->x < 540 && m->y >= HOU_HOST_Y && m->y < HOU_HOST_Y + HOU_ROW_H) over = 0;
    else if (m->x >= 100 && m->x < 540 && m->y >= HOU_LIST_Y && m->y < HOU_LIST_Y + HOU_SHOWN * HOU_ROW_H) {
        int at = hou.top + (int)(m->y - HOU_LIST_Y) / HOU_ROW_H;
        if (at < hou.room_count) over = at + 1;
    }
    if (over >= 0 && (m->dx || m->dy || m->pressed) && over != hou.row) hou.row = over, sfx = HOU_SFX_UP;
    if (hou.row - 1 >= hou.top + HOU_SHOWN) hou.top = hou.row - HOU_SHOWN;
    if (hou.row && hou.row - 1 < hou.top) hou.top = hou.row - 1;
    if (hou.top > hou.room_count - HOU_SHOWN) hou.top = hou.room_count > HOU_SHOWN ? hou.room_count - HOU_SHOWN : 0;
    snprintf(hou.on, sizeof hou.on, "%s", hou.row ? hou.rooms[hou.row - 1].join : "");
    if (hou_back(pressed, m) || hou_prompt_at(m) == 3) {
        hou_goto(HOU_CLOSED);
        return HOU_SFX_CLOSE;
    }
    if (!(pressed & (HOST_PAD_A | HOST_PAD_START)) && !(over >= 0 && (m->pressed & 1)) && hou_prompt_at(m) != 0)
        return sfx;
    if (!hou.row) return hou_host();
    NpMatchRoom picked = hou.rooms[hou.row - 1];
    if (picked.max && picked.used >= picked.max) return HOU_SFX_ERROR;
    return hou_join(&picked);
}

/* The room, each tick: a host's public listing and its guests' return codes, a guest's own through the lobby. */
static void hou_room_net(const NpNativeStatus *st)
{
    int players = 0;
    for (int i = 0; i < 8; i++) players += (int)(st->seats >> i & 1u);
    if (hou.join_to[0]) {
        if (hou.join_id[0] && st->code[0] && !st->linked) np_match_guest(hou.join_id, st->code);
        return;
    }
    if (st->phase != NP_NATIVE_HOSTING) {
        hou_unlist();
        return;
    }
    char signal[96];
    u8 digest[NET_DIGEST];
    hou_digest(digest);
    if (np_match_host(HOU_GAME_ID, digest, hou.name, players, 4, st->code, st->reach, signal, sizeof signal))
        np_native_punch(signal);
    hou.listed |= st->reach == 2;
}

static u32 hou_lobby_input(u32 pressed, const PgNativeMouse *m, const NpNativeStatus *st)
{
    int host = st->phase == NP_NATIVE_HOSTING, clicked = hou_prompt_at(m);
    if (hou_back(pressed, m) || clicked == 3) {
        np_native_leave();
        hou_unlist();
        hou_goto(HOU_ONLINE);
        return HOU_SFX_CLOSE;
    }
    if (host && ((pressed & (HOST_PAD_A | HOST_PAD_START)) || clicked == 0)) {
        hou_unlist();
        np_native_start();
        return HOU_SFX_CONFIRM;
    }
    hou_room_net(st);
    return 0;
}

static u32 hou_screen_step(u32 pressed, const PgNativeMouse *m)
{
    NpNativeStatus st;
    np_native_status(&st);
    if (hou.screen == HOU_LOBBY) {
        if (st.phase == NP_NATIVE_OFF && st.notice[0]) return hou_fail();
        /* started, or the shared Online panel took the room over */
        if (st.phase == NP_NATIVE_OFF || st.phase == NP_NATIVE_LIVE) {
            hou_unlist();
            hou_close();
            return 0;
        }
        return hou_lobby_input(pressed, m, &st);
    }
    if (hou.screen == HOU_ONLINE) return hou_online_step(pressed, m);
    if ((pressed & (HOST_PAD_A | HOST_PAD_START)) || hou_back(pressed, m) || (m->pressed & 1)) {
        hou_goto(HOU_ONLINE);
        return HOU_SFX_CONFIRM;
    }
    return 0;
}

/* One offline tick: the sound it makes, the pad as the game is to see it, and a row of the main menu to light or put
 * out. row: the retail row lit now, -1 none or not on the main menu. */
static u32 hou_menu_input(HostPad *pad, int row, u32 *light)
{
    PgNativeMouse m = {0};
    u32 page = hou_page(), sfx = 0;
    int open = hou.screen != HOU_CLOSED;
    hou.online = hou.entering = 0;
    hou.button = page && rd32(page) == HOU_MAIN && hou_stacked();
    if (!port_addon_enabled("hitz_desktop"))
        pg_native_mouse_mode(hou.button || open ? PG_MOUSE_POINTER : PG_MOUSE_LAYOUT);
    if (!pg_native_mouse(&m) || !m.captured) {
        memset(&m, 0, sizeof m);
        m.x = m.y = -1;
    }
    u32 keys = pad->buttons;
    if (pad->x < -64) keys |= HOST_PAD_LEFT;
    if (pad->x > 64) keys |= HOST_PAD_RIGHT;
    if (pad->y < -64) keys |= HOST_PAD_UP;
    if (pad->y > 64) keys |= HOST_PAD_DOWN;
    u32 pressed = keys & ~hou.held;
    hou.held = keys;
    hou.consumed &= keys;
    if (open) sfx = hou_screen_step(pressed, &m);
    else if (hou.button) sfx = hou_button_input(pressed, keys, &m, pad, row, light);
    else hou.focused = 0;
    if (open || hou.screen != HOU_CLOSED) hou.consumed |= keys; /* held keys stay ours until released */
    if (hou.screen != HOU_CLOSED) pad->buttons = 0, pad->l = pad->r = 0, pad->x = pad->y = 0;
    pad->buttons &= ~hou.consumed;
    if (hou.consumed & HOU_DIRS) pad->x = pad->y = 0;
    xbp_local.modal = hou.screen != HOU_CLOSED;
    return sfx;
}
