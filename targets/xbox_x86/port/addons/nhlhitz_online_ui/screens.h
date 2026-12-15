/* The screens' drawing: each screen over the main menu, and the base's overlay with the online button, the online
 * entry card and the last match's notice. Input and state are lobby.h's, the button's stack.h's. */
static void hou_row_draw(int y, int lit, const char *label, const char *value)
{
    u32 color = lit ? 0xFFFFF000u : 0xFFFFFFFFu;
    if (lit) hou_image(HOU_I_GLOW, 110, (f32)y + 4, 420, 28, 0xC0FFFFFFu);
    if (!value) hou_text_fit(HOU_F_BOLD, 320, (f32)y + 6, 420, color, label);
    else {
        hou_text(HOU_F_BOLD, 130, (f32)y + 6, 1, color, 0, label);
        hou_text(HOU_F_BOLD, 510, (f32)y + 6, 1, color, 2, value);
    }
}

static void hou_prompt(int slot, int icon, const char *label)
{
    f32 x = (f32)hou_prompt_x[slot];
    hou_part(hou_picture(icon), x, HOU_PROMPT_Y + 1, 18, 18, 0, 0, 1, 1, 0xFFFFFFFFu);
    hou_text(HOU_F_ITALIC, x + 20, HOU_PROMPT_Y + 1, .72f, 0xFFFFFFFFu, 0, label);
}

static void hou_room_draw(const NpNativeStatus *st)
{
    int host = st->phase == NP_NATIVE_HOSTING || (st->phase == NP_NATIVE_STARTING && st->seat == 0), players = 0;
    u32 seats = st->seats | (!host && st->linked ? 1u : 0);
    for (int i = 0; i < 4; i++) {
        f32 x = (f32)(94 + i * 117);
        int lit = (seats >> i & 1u) != 0, you = st->seat == i;
        char label[16];
        players += lit;
        hou_part(you ? hou_picture(HOU_I_PAD1 + i) : hou_view(HOU_I_PAD1 + i), x, 112, 100, 100, 0, 0, 1, 1,
                 lit ? 0xFFFFFFFFu : 0x50FFFFFFu);
        snprintf(label, sizeof label, "player %d", i + 1);
        hou_text(HOU_F_ITALIC, x + 50, 214, 1, you ? 0xFFFFF000u : 0xFFFFFFFFu, 1, you ? "you" : lit ? label : "open");
    }
    char line[96];
    if (host) hou_text(HOU_F_ITALIC, 320, 270, 1, 0xFF00F0FFu, 1, "public room");
    if (st->phase == NP_NATIVE_STARTING) snprintf(line, sizeof line, "starting the match...");
    else if (!host) snprintf(line, sizeof line, st->linked ? "connected. waiting for the host to start"
                                                          : "looking for the room...");
    else if (players < 2) snprintf(line, sizeof line, "waiting for players...");
    else snprintf(line, sizeof line, "%d players in the room", players);
    hou_text_fit(HOU_F_BOLD, 320, 340, 470, 0xFFFFF000u, line);
    if (st->phase == NP_NATIVE_HOSTING) {
        hou_prompt(0, HOU_I_ACCEPT, "start");
    }
    hou_prompt(3, HOU_I_BACK, "cancel");
}

/* Host room over the open rooms, all on one screen. */
static void hou_online_draw(void)
{
    hou_row_draw(HOU_HOST_Y, !hou.row, "host room", NULL);
    hou_text(HOU_F_ITALIC, 130, HOU_LIST_Y - 24, 1, 0xFF00F0FFu, 0, "open rooms");
    hou_fill(130, HOU_LIST_Y - 5, 380, 1, 0x80FFFFFFu);
    for (int i = hou.top; i < hou.room_count && i < hou.top + HOU_SHOWN; i++) {
        const NpMatchRoom *r = &hou.rooms[i];
        char seats[16];
        if (r->max) snprintf(seats, sizeof seats, "%d/%d", r->used, r->max);
        hou_row_draw(HOU_LIST_Y + (i - hou.top) * HOU_ROW_H, hou.row == i + 1, r->name, r->max ? seats : "lan");
    }
    if (hou.top + HOU_SHOWN < hou.room_count) hou_text(HOU_F_ITALIC, 510, HOU_LIST_Y - 24, 1, 0xFF00F0FFu, 2, "more below");
    if (!hou.room_count)
        hou_text(HOU_F_ITALIC, 320, HOU_LIST_Y + 40, 1, 0xFFFFFFFFu, 1,
                 np_match_lobby_answered() ? "no rooms yet" : "searching for rooms...");
}

static void hou_screen_draw(void)
{
    NpNativeStatus st;
    np_native_status(&st);
    hou_dim(0x80000000u);
    hou_panel(60, 62, 520, 352, 0xE0);
    int hosting = st.phase == NP_NATIVE_HOSTING || (st.phase == NP_NATIVE_STARTING && st.seat == 0);
    hou_text(HOU_F_TITLE, 320, 76, 1, 0xFFFFFFFFu, 1,
             hou.screen == HOU_LOBBY ? hosting ? "host room" : "join room" : "online");
    if (hou.screen == HOU_LOBBY) {
        hou_room_draw(&st);
        return;
    }
    if (hou.screen == HOU_ONLINE) hou_online_draw();
    else hou_paragraph(320, 170, 440, 0xFFFFFFFFu, hou.message);
    hou_prompt(0, HOU_I_ACCEPT, hou.screen == HOU_MESSAGE ? "ok" : "select");
    hou_prompt(3, HOU_I_BACK, "back");
}

/* The base's overlay, over the finished frame on the game thread. */
static void hou_overlay(void)
{
    if (xbp_state_loading || !g_gfx.dev || !g_gfx.frame_rtv || (xbp_net_active() && !hou.entering)) return;
    NpNativeStatus st;
    np_native_status(&st);
    int online = xbp_net_active();
    int card = online && hou.entering, screen = !online && hou.screen != HOU_CLOSED;
    u32 page = online ? 0 : hou_page();
    int button = !online && !screen && hou.button && page && rd32(page) == HOU_MAIN;
    /* Why the last match ended, once the game is back on its own; ten seconds. */
    int notice = !online && !screen && st.notice[0];
    if (!button) hou.shown_at = 0;
    else if (!hou.shown_at) hou.shown_at = GetTickCount64();
    if (!notice) hou.notice_at = 0;
    else if (!hou.notice_at) hou.notice_at = GetTickCount64();
    else if (GetTickCount64() - hou.notice_at > 10000) np_native_leave(), notice = 0;
    if ((!card && !screen && !button && !notice) || !hou_load() || !hou_gpu_ready()) return;
    hou_begin();
    if (screen) hou_screen_draw();
    if (button) hou_button_draw();
    if (card) {
        char line[64];
        int players = 0;
        for (u32 bit = 0; bit < 8; bit++) players += (st.seats >> bit & 1u) != 0;
        /* a guest may not know the count yet: then its own seat */
        if (players >= 2) snprintf(line, sizeof line, "ENTERING ONLINE EXHIBITION - SEATS 1..%d", players);
        else snprintf(line, sizeof line, "ENTERING ONLINE EXHIBITION - YOU ARE SEAT %d", xbp_net_seat() + 1);
        hou_panel(90, 390, 460, 52, 0xD0);
        hou_text_fit(HOU_F_BOLD, 320, 404, 436, 0xFFFFF000u, line);
    }
    if (notice) {
        hou_panel(40, 370, 560, 84, 0xE0);
        hou_paragraph(320, 388, 530, 0xFFFFFFFFu, st.notice);
    }
    hou_end();
}
