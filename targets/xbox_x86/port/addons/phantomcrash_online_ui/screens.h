/* The online screen, the SYSTEM INFORMATION window and the main menu's ONLINE row. */
#define PCO_WHITE 0xFFFFFFFFu
#define PCO_GOLD 0xFFFEB000u /* VS MODE's joined colour */

static u32 pco_pulse(u32 rgb)
{
    f32 wave = fabsf((f32)(GetTickCount64() % 900) / 450.f - 1);
    return (u32)(96 + 159 * wave) << 24 | (rgb & 0xFFFFFFu);
}

/* The disc's A B X Y discs. */
static f32 pco_prompt(f32 x, f32 y, int button, const char *label)
{
    static const int at[4] = {240, 256, 352, 368};
    pco_sprite(PCO_T_HINTS, at[button], 184, at[button] + 16, 200, x, y, PCO_WHITE);
    return x + 28 + pco_line(x + 19, y + 1, 0.8f, PCO_WHITE, label, 1);
}

/* A list row on VS MODE's strip box; the highlighted one is filled. */
static void pco_strip(f32 x, f32 y, f32 w, int lit)
{
    u32 edge = lit ? PCO_GOLD : 0xC0FFFFFFu;
    pco_fill(x + 4, y + 3, w - 8, 18, lit ? 0xB0604000u : 0xB0000000u);
    pco_cut(PCO_T_VS, 672, 776, 24, 48, x, y, 12, 24, edge);
    pco_cut(PCO_T_VS, 696, 776, 176, 48, x + 12, y, w - 24, 24, edge);
    pco_cut(PCO_T_VS, 872, 776, 24, 48, x + w - 12, y, 12, 24, edge);
}

/* A card in the frame of a lit save slot plate: its lower corners and clean spans, the top a mirror of the foot. */
static void pco_card(f32 x, f32 y, f32 w, f32 h)
{
    static const f32 col[3][2] = {{772, 24}, {796, 8}, {868, 24}};
    f32 xs[3] = {x, x + 24, x + w - 24}, ws[3] = {24, w - 48, 24};
    for (int i = 0; i < 3; i++) {
        pco_cut(PCO_T_SAVE, col[i][0], 150, col[i][1], -24, xs[i], y, ws[i], 24, PCO_WHITE);
        pco_cut(PCO_T_SAVE, col[i][0], 110, col[i][1], 8, xs[i], y + 24, ws[i], h - 48, PCO_WHITE);
        pco_cut(PCO_T_SAVE, col[i][0], 126, col[i][1], 24, xs[i], y + h - 24, ws[i], 24, PCO_WHITE);
    }
}

/* The game's small 8x16 digits; a room that did not answer shows dashes. */
static void pco_digits(f32 right, f32 y, int value, u32 argb)
{
    int n = 0;
    do {
        int d = value < 0 ? 11 : value % 10;
        pco_sprite(PCO_T_WINDOW, 504, d * 16, 512, d * 16 + 16, right - (f32)(++n * 8), y, argb);
        value = value < 0 ? -(n < 2) : value / 10;
    } while (value && n < 4);
}

static void pco_paragraph(f32 x, f32 y, f32 width, u32 argb, const char *s, f32 step)
{
    char line[180];
    while (*s) {
        int fit = 0;
        for (int i = 0; i < (int)sizeof line - 1; i++) {
            if (s[i] && s[i] != ' ') continue;
            memcpy(line, s, (size_t)i);
            line[i] = 0;
            if (fit && pco_line(0, 0, 1, 0, line, 0) > width) break;
            fit = i;
            if (!s[i]) break;
        }
        if (!fit) fit = (int)strnlen(s, sizeof line - 1);
        memcpy(line, s, (size_t)fit);
        line[fit] = 0;
        pco_text(x, y, width, argb, 0, line);
        y += step;
        s += fit;
        while (*s == ' ') s++;
    }
}

/* The disc's SYSTEM INFORMATION window, growing from a tenth as the game grows it. 1 when full size. */
static int pco_window(f32 x, f32 y, f32 w, f32 h)
{
    f32 ms = (f32)(GetTickCount64() - pco.opened_at);
    f32 kx = 0.1f + ms * 0.009f, ky = 0.1f + ms * 0.018f;
    kx = kx > 1 ? 1 : kx, ky = ky > 1 ? 1 : ky;
    f32 cx = x + w / 2, cy = y + h / 2;
    w *= kx, h *= ky;
    f32 top = 44 * ky, foot = 24 * ky;
    x = cx - w / 2, y = cy - h / 2;
    pco_cut(PCO_T_WINDOW, 0, 0, 504, 44, x, y, w, top, PCO_WHITE);
    pco_cut(PCO_T_WINDOW, 0, 44, 504, 124, x, y + top, w, h - top - foot, PCO_WHITE);
    pco_cut(PCO_T_WINDOW, 0, 168, 504, 24, x, y + h - foot, w, foot, PCO_WHITE);
    return kx >= 1 && ky >= 1;
}

static void pco_message_draw(void)
{
    if (!pco_window(68, 144, 504, 192)) return;
    pco_paragraph(95, 193, 450, PCO_WHITE, pco.message, 18);
    pco_sprite(PCO_T_HINTS, 192, 160, 288, 184, 273, 297, PCO_WHITE);
    pco_sprite(PCO_T_HINTS, 288, 160, 384, 184, 273, 297, pco_pulse(PCO_WHITE));
}

static void pco_row(f32 y, int row, const char *label, const char *value)
{
    int lit = row == pco.row;
    pco_strip(36, y, 384, lit);
    pco_text(52, y + 3, 230, lit ? 0xFFFFE070u : PCO_WHITE, 0, label);
    if (value) pco_text(406, y + 3, 150, PCO_WHITE, 2, value);
}

static void pco_exit_button(int lit)
{
    pco_sprite(PCO_T_SAVE, 640, 480, 832, 520, 132, 346, PCO_WHITE);
    if (lit) pco_sprite(PCO_T_SAVE, 832, 480, 1024, 520, 132, 346, pco_pulse(PCO_WHITE));
}

static void pco_browse_draw(void)
{
    pco_row(102, 0, "HOST ROOM", NULL);
    pco_fill(36, 137, pco_line(0, 0, 1, 0, "OPEN ROOMS", 0) + 16, 20, 0xB0000000u);
    pco_text(44, 138, 0, PCO_GOLD, 0, "OPEN ROOMS");
    if (!pco_net.count) pco_text(52, 164, 360, PCO_WHITE, 0, "NO ROOMS YET - SEARCHING...");
    for (int i = pco.scroll; i < pco_net.count && i < pco.scroll + PCO_VISIBLE; i++) {
        const PcoRoom *r = &pco_net.room[i];
        f32 y = 158 + (f32)(i - pco.scroll) * 27;
        pco_strip(36, y, 384, pco.row == PCO_ACTIONS + i);
        pco_text(52, y + 3, 190, pco.row == PCO_ACTIONS + i ? 0xFFFFE070u : PCO_WHITE, 0, r->name);
        u32 shade = r->max && r->used >= r->max ? 0xFF909090u : PCO_WHITE; /* grey: full */
        if (r->max) { /* pilots in / seats */
            pco_digits(272, y + 4, r->used, shade);
            pco_text(280, y + 3, 0, shade, 1, "/");
            pco_digits(296, y + 4, r->max, shade);
        } else pco_text(300, y + 3, 52, shade, 2, "LAN");
        pco_digits(382, y + 4, r->ping, PCO_WHITE);
        pco_text(386, y + 3, 26, 0xFFC0C0C0u, 0, "MS");
    }
    if (pco.scroll > 0) pco_sprite(PCO_T_HINTS, 1008, 200, 1024, 216, 404, 140, PCO_WHITE);
    if (pco.scroll + PCO_VISIBLE < pco_net.count) pco_sprite(PCO_T_HINTS, 1008, 184, 1024, 200, 384, 140, PCO_WHITE);
    pco_exit_button(pco.row == PCO_ACTIONS + pco_net.count);
    pco_card(432, 102, 188, 236);
    int at = pco.row - PCO_ACTIONS;
    if (pco.row < PCO_ACTIONS)
        pco_paragraph(448, 122, 156, PCO_WHITE,
                      "Opens a public room for up to four pilots. Start it with any number in.",
                      22);
    else if (at < pco_net.count) {
        const PcoRoom *r = &pco_net.room[at];
        char line[64];
        pco_text(526, 122, 156, PCO_GOLD, 1, r->name);
        if (r->max) snprintf(line, sizeof line, "PILOTS %d/%d", r->used, r->max);
        else snprintf(line, sizeof line, "PILOTS ?");
        pco_text(448, 156, 156, PCO_WHITE, 0, line);
        if (r->ping >= 0) snprintf(line, sizeof line, "PING %d MS", r->ping);
        else snprintf(line, sizeof line, "PING ---");
        pco_text(448, 182, 156, PCO_WHITE, 0, line);
        pco_text(448, 208, 156, PCO_WHITE, 0, r->listed ? "INTERNET ROOM" : "THIS NETWORK");
        pco_paragraph(448, 244, 156, 0xFFD0D0D0u,
                      r->listed ? "Same version as yours." : "Version is checked when you join.", 20);
    }
    f32 x = pco_prompt(36, 396, 0, "SELECT");
    pco_prompt(x, 396, 1, "BACK");
}

/* Over the game's own main menu: ONLINE under VS MODE's neighbours, pulsing when the cursor is on it. */
static void pco_menu_row_draw(void)
{
    pco_sprite(PCO_T_PLATE, 0, 0, 192, 40, 225, 371, PCO_WHITE);
    if (pco_cursor() == 3u) pco_sprite(PCO_T_PLATE, 0, 40, 192, 80, 225, 371, pco_pulse(PCO_WHITE));
}
