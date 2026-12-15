/* "online" heads the main menu's button stack. The seven retail buttons are placed by mainmenu.fng; their positions
 * are rewritten as the front end reads the package, so all eight sit on one curve. The eighth is drawn here with the
 * disc's arc art. Offline only: an online copy keeps the retail layout, the same on every copy. */
#define HOU_OWNER 0x484F5549u
#define HOU_FNG 0x17c570u    /* the front end's package reader: thiscall, the package's bytes at [this + 4] */
#define HOU_FIND 0xce180u    /* a page's object by name */
#define HOU_SCRIPT 0x178760u /* an object's script by name hash */
#define HOU_PICKED 0x100u    /* in a tape record: light the row again */
enum { HOU_ROWS = 7, HOU_OX = 494, HOU_OY = 44 }; /* online's own place: the text's centre */

static const struct { const char *button, *arc, *frame; f32 dx, dy; } hou_stack[HOU_ROWS] = {
    {"exhibition", "Orb 1", "EXHI_FRAME", -24, 30},
    {"franchise", "Orb 2", "FRAN_FRAME", -16, 22},
    {"season", "Orb 3", "SEA_FRAME", -12, 21},
    {"mini_games", "Orb 4", "MINI_FRAME", -10, 17},
    {"TOURNEY", "Orb 5", "TOUR_FRAME", 0, 9},
    {"hockey school", "orb 6", "HOCK_FRAME", -5, 9},
    {"options", "orb 7", "OPT_FRAME", 0, 7},
};

/* The stack is eight high whenever this copy can offer online play. hitz_desktop's pointer map follows. */
static int hou_stacked(void) { return !xbp_net_active() && (np_live_available() || np_ui_menu_shot()); }

static u16 hou_u16(const u8 *p)
{
    u16 v;
    memcpy(&v, p, 2);
    return v;
}

/* One script of an object: its second three-float track is the position. Adds to the track's base. */
static void hou_move(u8 *p, u32 n, f32 dx, f32 dy)
{
    int vectors = 0, kind = 0;
    for (u32 at = 0; at + 4 <= n; at += 4u + hou_u16(p + at + 2)) {
        u32 len = hou_u16(p + at + 2);
        if (len > n - at - 4) return;
        if (!memcmp(p + at, "FI", 2) && len) kind = p[at + 4];
        if (!memcmp(p + at, "Kd", 2) && kind == 4 && len >= 16 && ++vectors == 2) {
            f32 x, y;
            memcpy(&x, p + at + 8, 4), memcpy(&y, p + at + 12, 4);
            x += dx, y += dy;
            memcpy(p + at + 8, &x, 4), memcpy(p + at + 12, &y, 4);
        }
    }
}

/* One object of the package: moved when it is a button of the stack or the group of that button's arc. */
static void hou_object_move(u8 *p, u32 n)
{
    int row = -1;
    for (u32 at = 0; at + 8 <= n; at += 8u + hou_u32(p + at + 4)) {
        u32 len = hou_u32(p + at + 4);
        u8 *body = p + at + 8;
        if (len > n - at - 8) return;
        if (!memcmp(p + at, "ObjD", 4)) {
            for (u32 k = 0; k + 4 <= len; k += 4u + hou_u16(body + k + 2)) {
                u32 size = hou_u16(body + k + 2);
                if (memcmp(body + k, "On", 2) || !size || size > len - k - 4 || body[k + 3 + size]) continue;
                for (int r = 0; r < HOU_ROWS; r++)
                    if (!strcmp((char *)body + k + 4, hou_stack[r].button) || !strcmp((char *)body + k + 4, hou_stack[r].arc))
                        row = r;
            }
        } else if (row >= 0 && !memcmp(p + at, "Scrp", 4))
            hou_move(body, len, hou_stack[row].dx, hou_stack[row].dy);
    }
}

/* The package reader is about to parse mainmenu.fng. A fresh copy only: exhibition's Init still at (88, -187). */
static void hou_fng(XbCpu *cpu, u32 addr, void *ctx)
{
    (void)addr, (void)ctx;
    u32 data = rd32(cpu->ecx + 4);
    if (!hou_stacked() || !xbp_ram(data, 0x40) || rd32(data) != 0xE76E4546u) return;
    u32 size = rd32(data + 4) + 8u;
    u8 *p = xbp_ram(data, size);
    if (!p || size < 0x40 || memcmp(p + 0x28, "mainmenu.fng", 13)) return;
    for (u32 at = 8; at + 8 <= size; at += 8u + hou_u32(p + at + 4)) {
        u32 len = hou_u32(p + at + 4);
        if (len > size - at - 8) return;
        if (memcmp(p + at, "Obj\xcc", 4)) continue;
        u8 *list = p + at + 8;
        static const u8 fresh[12] = {0, 0, 0xB0, 0x42, 0, 0, 0x3B, 0xC3, 0, 0, 0x8C, 0x42};
        int found = 0;
        for (u32 i = 0; i + sizeof fresh <= len && i < 0x400 && !found; i++) found = !memcmp(list + i, fresh, sizeof fresh);
        for (u32 k = 0; found && k + 8 <= len; k += 8u + hou_u32(list + k + 4)) {
            u32 each = hou_u32(list + k + 4);
            if (each > len - k - 8) break;
            if (!memcmp(list + k, "FOb\xea", 4)) hou_object_move(list + k + 8, each);
        }
        port_log("hitz online: main menu stack %s\n", found ? "laid out" : "left as it is");
    }
}

/* The front end's name hash. */
static u32 hou_name(const char *s)
{
    u32 h = 0xFFFFFFFFu;
    for (; *s; s++) h = h * 33u + (u32)toupper((u8)*s);
    return h;
}

static u32 hou_find(const XbCpu *cpu, u32 page, const char *name)
{
    XbCpu call = *cpu;
    call.esp -= 64;
    u32 at = call.esp, n = (u32)strlen(name) + 1u;
    u8 *text = xbp_ram(at, n);
    if (!text) return 0;
    memcpy(text, name, n);
    call.ecx = page;
    u32 object = xbp_guest_call(&call, HOU_FIND, 1, &at);
    return object && xbp_ram(object, 0x54) ? object : 0;
}

static void hou_set_script(const XbCpu *cpu, u32 object, const char *script)
{
    if (!object) return;
    XbCpu call = *cpu;
    u32 hash = hou_name(script);
    call.ecx = object;
    xbp_guest_call(&call, HOU_SCRIPT, 1, &hash);
}

/* The retail row that is lit, or -1. Runs on live and replayed ticks alike. */
static int hou_lit_row(const XbCpu *cpu, u32 page)
{
    u32 lit = hou_name("hilight");
    for (int row = 0; row < HOU_ROWS; row++) {
        u32 object = hou_find(cpu, page, hou_stack[row].button), script = object ? rd32(object + 0x50) : 0;
        if (script && xbp_ram(script, 0x60) && rd32(script + 0x5c) == lit) return row;
    }
    return -1;
}

/* code: the row + 1, with HOU_PICKED to light it, without to put it out while online has the highlight. */
static void hou_light(const XbCpu *cpu, u32 code)
{
    u32 page = hou_page(), row = (code & 0xFFu) - 1u;
    if (!page || rd32(page) != HOU_MAIN || row >= HOU_ROWS) return;
    int on = (code & HOU_PICKED) != 0;
    hou_set_script(cpu, hou_find(cpu, page, hou_stack[row].button), on ? "hilight" : "unhilight");
    hou_set_script(cpu, hou_find(cpu, page, hou_stack[row].frame), on ? "HILIGHT PULSE" : "UNHILIGHT");
}

/* The arc and word at the game's own sizes, sliding in from the right as the other seven do. */
static void hou_button_draw(void)
{
    u64 now = GetTickCount64();
    u32 frame = 0xFFFFFFFFu, word = 0xFFFFFFFFu;
    f32 in = (f32)(now - hou.shown_at) / 100.f, x = HOU_OX + (in < 1 ? 340 * (1 - in) : 0), scale = 1.15f;
    if (hou.focused) {
        f32 wave = fabsf((f32)(now % 720) / 360.f - 1); /* 1, 0, 1 over 720 ms */
        frame = (u32)(128 + 127 * wave) << 24 | 0xE00000u;
        word = 0xFFFFF000u;
        if (now - hou.pop_at < 40) scale *= 1.3f;
        else if (now - hou.pop_at < 80) scale *= 1.1f;
    }
    hou_image(HOU_I_FRAME, x - 142, HOU_OY - 42, 256, 64, frame);
    hou_image(HOU_I_GLOW, x - 127, HOU_OY - 20, 256, 32, 0xFFFFFFFFu);
    hou_text(HOU_F_BOLD, x, HOU_OY - 13 * scale, scale, word, 1, "online");
}

/* The main menu with no screen open. Up from exhibition and down from options reach online; the game's own wrap
 * takes the cursor on to the other end. light: a row for hou_light, taped. */
static u32 hou_button_input(u32 pressed, u32 keys, const PgNativeMouse *m, HostPad *pad, int row, u32 *light)
{
    int over = m->x >= 400 && m->x < 600 && m->y >= 18 && m->y < 70;
    int was = hou.focused;
    u32 sfx = 0, taken = 0;
    if (!was && row >= 0) hou.home = row;
    if (m->dx || m->dy || m->pressed) hou.focused = over;
    if (!was && !hou.focused) {
        u32 end = row == 0 ? HOST_PAD_UP : row == HOU_ROWS - 1 ? HOST_PAD_DOWN : 0;
        if (pressed & end) hou.focused = 1;
        taken |= keys & end; /* held, the game's repeat would go round past online */
    } else if (was && (pressed & (HOST_PAD_UP | HOST_PAD_DOWN))) {
        int to = pressed & HOST_PAD_DOWN ? 0 : HOU_ROWS - 1;
        hou.focused = 0;
        if (hou.home == to) {
            taken |= pressed & (HOST_PAD_UP | HOST_PAD_DOWN);
            sfx = to ? HOU_SFX_UP : HOU_SFX_DOWN;
        }
    } else if (was && (pressed & HOST_PAD_B)) {
        hou.focused = 0;
        taken |= HOST_PAD_B;
        sfx = HOU_SFX_DOWN;
    }
    if (hou.focused != was) {
        *light = (u32)(hou.home + 1) | (hou.focused ? 0 : HOU_PICKED);
        if (hou.focused) sfx = HOU_SFX_UP, hou.pop_at = GetTickCount64();
    }
    if ((over && (m->pressed & 1)) || (hou.focused && (pressed & (HOST_PAD_A | HOST_PAD_START)))) {
        if (!was) *light = (u32)(hou.home + 1);
        hou.focused = 1;
        hou_settings();
        hou_goto(HOU_ONLINE);
        return HOU_SFX_OPEN;
    }
    hou.consumed |= taken;
    if (hou.focused) pad->buttons &= ~(u32)(HOST_PAD_A | HOST_PAD_START | HOST_PAD_B);
    return sfx;
}
