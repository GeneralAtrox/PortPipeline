/* The four-pilot lobby on VS MODE's own player bays (vs_mode2_tex), and the base's overlay. */
typedef struct PcoBay { s16 px, py, x, y, lx, ly, ex, ey, yx, yy, nx, ny, hx, hy; } PcoBay;
static const PcoBay pco_bays[4] = {
    /* panel texels, panel at, label texels, enter at, your SV at, no entry at, hint at */
    {640, 160, 50, 96, 840, 680, 90, 128, 71, 133, 65, 135, 123, 105},
    {640, 304, 320, 96, 896, 816, 333, 128, 327, 133, 336, 135, 343, 105},
    {0, 480, 50, 237, 744, 880, 90, 280, 71, 272, 65, 274, 123, 341},
    {272, 480, 320, 237, 872, 880, 333, 280, 327, 272, 336, 274, 343, 341},
};
static const s16 pco_labels[4][2] = {{64, 204}, {445, 204}, {64, 246}, {445, 246}};

static void pco_bay(int i, int joined, int you, int known)
{
    const PcoBay *b = &pco_bays[i];
    f32 grow = (f32)(GetTickCount64() - pco.opened_at) / 333.f; /* as VS MODE: out from the corner nearest the middle */
    f32 k = grow < 1 ? grow : 1, w = 272 * k, h = 144 * k;
    pco_cut(PCO_T_VS, b->px, b->py, 272, 144, (f32)b->x + (i & 1 ? 0 : 272 - w), (f32)b->y + (i & 2 ? 0 : 144 - h), w, h,
            joined ? PCO_GOLD : PCO_WHITE);
    if (k < 1) return;
    pco_sprite(PCO_T_VS, b->lx, b->ly, b->lx + 128, b->ly + 24, pco_labels[i][0], pco_labels[i][1], PCO_WHITE);
    if (you) pco_sprite(PCO_T_VS, 0, 704, 240, 776, b->yx, b->yy, PCO_WHITE);
    if (joined) pco_sprite(PCO_T_VS, 808, 480, 1024, 544, b->ex, (f32)(b->ey + (you ? 14 : 0)), PCO_WHITE);
    else if (known) pco_sprite(PCO_T_VS, 808, 544, 1024, 608, b->ex, b->ey, pco_pulse(PCO_WHITE));
    else pco_sprite(PCO_T_VS, 768, 704, 1016, 768, b->nx, b->ny, PCO_WHITE);
}

static void pco_ready_draw(void)
{
    pco_fill(0, 96, 640, 285, 0x80000000u);
    pco_sprite(PCO_T_VS, 640, 0, 952, 160, 164, 159, PCO_WHITE);
    pco_sprite(PCO_T_VS, 288, 624, 560, 704, 188, 183, PCO_WHITE);
    pco_sprite(PCO_T_VS, 912, 416, 992, 448, 236, 272, pco.yes ? pco_pulse(PCO_GOLD) : 0x80FFFFFFu);
    pco_sprite(PCO_T_VS, 912, 272, 992, 304, 319, 272, pco.yes ? 0x80FFFFFFu : pco_pulse(PCO_GOLD));
}

static void pco_lobby_draw(void)
{
    NpNativeStatus st;
    np_native_status(&st);
    int guest = pco.join_to[0] != 0;
    u32 seats = st.seats | (!guest || st.linked ? 1u : 0);
    int players = pco_players(seats), you = guest ? st.seat : 0;
    for (int i = 0; i < 4; i++) pco_bay(i, (seats >> i & 1u) != 0, you == i, !guest || st.linked);
    if (!guest) pco_sprite(PCO_T_VS, 816, 448, 992, 480, 123, 105, PCO_WHITE);
    char line[120];
    /* In the gap between the four bays: what the room is waiting for, and who can see it. */
    if (st.phase == NP_NATIVE_STARTING) snprintf(line, sizeof line, "STARTING...");
    else if (guest) snprintf(line, sizeof line, st.linked ? "WAITING FOR HOST" : "LOOKING FOR ROOM...");
    else if (players < 2) snprintf(line, sizeof line, "WAITING FOR PILOTS");
    else snprintf(line, sizeof line, "%d PILOTS IN", players);
    pco_fill(212, 214, 216, guest ? 28.f : 50.f, 0xB0000000u);
    pco_text(320, 219, 204, PCO_GOLD, 1, line);
    if (!guest) pco_text(320, 241, 204, PCO_WHITE, 1, "PUBLIC ROOM");
    f32 x = 20;
    if (!guest && st.phase == NP_NATIVE_HOSTING) x = pco_prompt(x, 394, 0, "START");
    pco_prompt(x, 394, 1, "LEAVE");
    if (pco.ready) pco_ready_draw();
}

static void pco_screen_draw(void)
{
    static const char *const titles[] = {"", "ONLINE", "HOST", "ONLINE", "ONLINE", "ONLINE"};
    pco_backdrop();
    if (pco.screen == PCO_MESSAGE) pco_message_draw();
    else {
        pco_text(24, 48, 100, PCO_WHITE, 0, titles[pco.screen]);
        if (pco.screen == PCO_BROWSE) pco_browse_draw();
        else if (pco.screen == PCO_LOBBY) pco_lobby_draw();
    }
}

/* The base's overlay, over the finished frame on the game thread. */
static void pco_overlay(void)
{
    if (xbp_state_loading || !g_gfx.dev || !g_gfx.frame_rtv || (xbp_net_active() && !pco.entering)) return;
    int online = xbp_net_active();
    int card = online && pco.entering, screen = !online && pco.screen != PCO_CLOSED;
    int row = !online && !screen && pco.row_on && pco_menu_up();
    if ((!card && !screen && !row) || !pco_load() || !pco_gpu_ready()) return;
    pco_begin();
    if (screen) pco_screen_draw();
    if (row) pco_menu_row_draw();
    if (card) { /* while the host's seat walks to VS MODE */
        char line[64];
        snprintf(line, sizeof line, "ENTERING ONLINE VS MODE - YOU ARE PILOT %d", xbp_net_seat() + 1);
        pco_fill(90, 396, 460, 40, 0xD0000000u);
        pco_text(320, 407, 440, PCO_GOLD, 1, line);
    }
    pco_end();
}
