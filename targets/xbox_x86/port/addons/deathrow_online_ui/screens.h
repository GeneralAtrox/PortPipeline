/* 640x480 BlitzMenuPage coordinates. The wheel keeps rendering underneath. */
#define DRO_INK 0xffeff0f0u
#define DRO_ICE 0xff91dafaU
#define DRO_ORANGE 0xffff912bu
static void dro_rect(float x, float y, float w, float h, u32 color)
{
    dro_cut(DRO_WHITE, 0, 0, 1, 1, x, y, w, h, color);
}

static void dro_grid(float x, float y, float w, float h)
{
    dro_cut(DRO_GRID, 0, 0, w, h, x, y, w, h, 0x8affffff);
}

static float dro_text(int font, float x, float y, float size, u32 color, const char *text, float limit)
{
    int (*m)[256] = dro_metrics[font];
    float scale = size / 32;
    for (; *text; ++text) {
        unsigned c = (unsigned char)*text;
        if (c == ' ') {
            x += 8 * scale;
            continue;
        }
        if (c < 32 || c > 126) c = '?';
        float w = (float)(m[2][c] - m[0][c] + 1), h = (float)(m[3][c] - m[1][c] + 1);
        if (x + w * scale > limit) break;
        if (color) dro_cut(font, (float)m[0][c], (float)m[1][c], w, h, x, y, w * scale, size, color);
        x += (w + 2) * scale;
    }
    return x;
}

static void dro_line(float x, float y, float size, u32 color, const char *text)
{
    dro_text(DRO_FONT, x, y, size, color, text, 610);
}

static void dro_center(float x, float y, float size, u32 color, const char *text)
{
    dro_line(x - dro_text(DRO_FONT, 0, 0, size, 0, text, 640) / 2, y, size, color, text);
}

static void dro_button(float x, float sx, float sy, const char *label)
{
    dro_cut(DRO_BUTTONS, sx, sy, 25, 25, x, 432, 25, 25, 0xffffffff);
    dro_text(DRO_BLACK, x + 30, 438, 16, 0xffffffff, label, 605);
    dro_line(x + 29, 437, 16, DRO_INK, label);
}

static void dro_ping(float x, float y, int ms)
{
    char value[24] = "--";
    if (ms >= 0) sprintf_s(value, sizeof value, "%d ms", ms);
    int bars = ms < 0 ? 0 : ms < 55 ? 4 : ms < 100 ? 3 : ms < 175 ? 2 : 1;
    u32 color = bars > 2 ? 0xff78ff98 : bars == 2 ? 0xffffb752 : 0xffff6050;
    for (int i = 0; i < 4; ++i) {
        float at = x + (float)i * 10;
        dro_cut(DRO_GUI, 0, 243, 10, 10, at, y + 3, 9, 9, 0xffffffff);
        if (i < bars) dro_cut(DRO_GUI, 1, 232, 8, 8, at + 1, y + 4, 7, 7, color);
    }
    dro_line(x + 46, y, 15, DRO_INK, value);
}

static void dro_bar(float y, float h, int selected)
{
    dro_rect(44, y, 552, h, selected ? 0xc8ff7918 : 0x78142228);
    if (!selected) return;
    dro_cut(DRO_GUI, 0, 118, 127, 18, 44, y, 552, h, 0x35ff7918);
    dro_rect(44, y, 2, h, 0xffffba59);
    float pulse = 0.72f + 0.28f * sinf((float)(GetTickCount64() % 60000) * 0.006f);
    dro_cut(DRO_HUD, 407, 224, 24, 27, 46, y + (h - 27) / 2, 24, 27,
            ((u32)(pulse * 255) << 24) | 0xffffff);
}

static void dro_list(void)
{
    char buf[32];
    dro_bar(93, 38, !dro.row);
    dro_line(76, 101, 24, 0xfff5f7f8, "HOST ROOM");
    dro_line(480, 105, 16, DRO_INK, "4 PLAYERS MAX");
    dro_line(48, 139, 21, DRO_ICE, "OPEN ROOMS");
    sprintf_s(buf, sizeof buf, "%d", dro.count);
    dro_line(155, 141, 18, DRO_INK, buf);
    if (dro.message) dro_line(358, 141, 16, DRO_ORANGE, dro.message);
    dro_line(76, 163, 15, DRO_ICE, "ARENA HOST");
    dro_line(276, 163, 15, DRO_ICE, "SOURCE");
    dro_line(373, 163, 15, DRO_ICE, "PLAYERS");
    dro_line(478, 163, 15, DRO_ICE, "PING");
    dro_rect(44, 180, 552, 1, 0xff4482a2);
    if (!dro.count) dro_center(320, 265, 20, DRO_INK,
                               np_match_lobby_answered() ? "NO OPEN ROOMS" : "SEARCHING FOR ROOMS...");
    for (int i = dro.top; i < dro.count && i < dro.top + DRO_ROWS; ++i) {
        const NpMatchRoom *r = &dro.rooms[i];
        float y = (float)(DRO_FIRST + (i - dro.top) * DRO_PITCH);
        int focus = dro.row == i + 1;
        dro_bar(y, 26, focus);
        u32 ink = focus ? 0xfff5f7f8 : 0xffd4dce0;
        dro_text(DRO_FONT, 76, y + 5, 18, ink, r->name, 266);
        dro_line(276, y + 6, 15, ink, r->listed ? "ONLINE" : "LAN");
        if (r->max) sprintf_s(buf, sizeof buf, "%d / %d", r->used, r->max);
        else strcpy_s(buf, sizeof buf, "- / 4");
        dro_line(384, y + 5, 18, ink, buf);
        dro_ping(478, y + 6, dro.ping[i]);
    }
    if (dro.count > DRO_ROWS) {
        float step = 224.0f / (float)dro.count;
        dro_rect(599, 183, 3, 224, 0x90142228);
        dro_rect(599, 183 + step * (float)dro.top, 3, step * DRO_ROWS, DRO_ICE);
    }
    dro_button(52, 25, 0, "Back");
    dro_button(225, 75, 0, "Refresh");
    dro_button(446, 0, 0, dro.row ? "Join Room" : "Host Room");
}

static void dro_bays(void)
{
    const NpNativeStatus *st = &dro.status;
    int host = st->seat == 0, starting = st->phase == NP_NATIVE_STARTING;
    char buf[32];
    dro_line(52, 107, 24, DRO_ORANGE, "BLITZ LOCKER ROOM");
    dro_text(DRO_FONT, 302, 110, 18, DRO_INK, dro.name, 490);
    sprintf_s(buf, sizeof buf, "%d / 4", dro_taken(st->seats));
    dro_line(532, 107, 24, DRO_INK, buf);
    for (int i = 0; i < 4; ++i) {
        float x = 49 + (float)i * 137;
        int taken = (st->seats & (1u << i)) != 0, local = st->seat == i;
        dro_rect(x, 150, 130, 187, local ? 0xc0354d57 : 0xc0092231);
        dro_grid(x, 150, 130, 187);
        dro_rect(x, 150, 130, 30, local ? 0xc8ff7918 : 0xc0165473);
        sprintf_s(buf, sizeof buf, "SEAT %d%s", i + 1, !i ? "  [HOST]" : "");
        dro_center(x + 65, 157, 17, DRO_INK, buf);
        dro_cut(DRO_SLOTS, 194, 199, 62, 50, x + 27, 194, 76, 61, taken ? 0xffffffff : 0x50ffffff);
        dro_center(x + 65, 266, 18, taken ? DRO_INK : DRO_ICE, local ? "YOU" : taken ? "CONNECTED" : "OPEN");
        if (taken && dro.rtts[i]) dro_ping(x + 15, 301, (int)dro.rtts[i]);
        else if (taken) dro_center(x + 65, 301, 15, DRO_ICE, local ? "LOCAL" : "LINKED");
    }
    const char *status = starting ? "ENTERING ONLINE BLITZ..." :
        host ? (st->reach == 2 ? "PUBLIC ROOM  /  PRESS START TO PLAY" : "LAN ROOM  /  PRESS START TO PLAY") :
        st->seats ? "WAITING FOR HOST TO START" : "CONNECTING...";
    dro_cut(DRO_BOX, 0, 0, 512, 105, 100, 352, 440, 50, 0xffffffff);
    dro_center(320, 368, 20, DRO_INK, status);
    if (!starting) dro_button(52, 25, 0, "Leave Room");
    if (host && !starting) dro_button(436, 75, 25, "Start Match");
}

static void dro_overlay(void)
{
    if ((!dro.open && !dro.boot) || !g_gfx.dev || !dro_gpu_ready() || !dro_assets()) return;
    dro_begin();
    if (dro.boot) {
        dro_cut(DRO_BOX, 0, 0, 512, 105, 102, 198, 436, 84, 0xffffffff);
        dro_center(320, 229, 24, DRO_INK, "ENTERING ONLINE BLITZ...");
    } else {
        dro_rect(0, 0, 640, 480, 0x90041219);
        dro_rect(0, 47, 640, 32, 0xf018262e);
        dro_grid(0, 47, 640, 32);
        dro_line(52, 50, 28, DRO_INK, "ONLINE BLITZ");
        dro_line(389, 56, 16, DRO_ICE, "BLITZ GLOBAL NETWORK");
        dro_cut(DRO_NET, 0, 0, 128, 128, 553, 37, 52, 52, 0xefffffff);
        dro_rect(37, 87, 566, 329, 0xe5091924);
        dro_grid(37, 87, 566, 329);
        dro_rect(0, 429, 640, 32, 0xe418262e);
        dro_grid(0, 429, 640, 32);
        if (dro.staged) dro_bays();
        else dro_list();
    }
    dro_end();
}
