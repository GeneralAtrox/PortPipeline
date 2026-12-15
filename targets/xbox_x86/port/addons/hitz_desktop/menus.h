enum { HITZ_TOOLS = 0x4849545a };
static int hitz_request;
static const char *const hitz_levels[] = {"Skating practice (Hockey School)", "Scrimmage (Exhibition)"};

/* The FE package manager appends controllers at 138875. Read the last
 * controller every tick, including after closing Help and restoring RAM. */
static u32 hitz_page(void)
{
    u32 manager = rd32(0x491200);
    if (!manager || !xbp_ram(manager, 8)) return 0;
    u32 head = rd32(manager + 4);
    if (!head || !xbp_ram(head, 8)) return 0;
    u32 tail = rd32(head + 4);
    if (!tail || tail == head || !xbp_ram(tail, 12)) return 0;
    u32 page = rd32(tail + 8);
    return page && xbp_ram(page, 0x104) ? page : 0;
}

static int hitz_tools_enabled(void)
{
    return !xbp_net_active() && port_addon_enabled("hitz_practice");
}

static const PortMenuItem hitz_menu[] = {
    {"Game", "Practice and scrimmage", PORT_MENU_SUBMENU, NULL, NULL, NULL, hitz_levels, NULL,
     _countof(hitz_levels), hitz_tools_enabled, HITZ_TOOLS}
};

static void hitz_pick(int tag, int index)
{
    if (tag == HITZ_TOOLS && (unsigned)index < _countof(hitz_levels) && hitz_tools_enabled())
        hitz_request = index + 1;
}

/* Use the same ACTIVE BUTTON animation as the retail constructor (fbd04).
 * Never set the game mode, load a package, or dismiss a save prompt here. */
static int hitz_select(XbCpu *cpu, u32 page, unsigned row)
{
    static const u32 scripts[] = {0x2c5354, 0x2c5344, 0x2c5338, 0x2c5328, 0x2c531c, 0x2c5308, 0x2c52fc};
    u32 name = 0x2c5364;
    if (!page || rd32(page) != HITZ_MAIN || row >= _countof(scripts)) return 0;
    XbCpu call = *cpu;
    call.ecx = page;
    u32 button = xbp_guest_call(&call, 0xce180, 1, &name);
    if (!button || !xbp_ram(button, 0x54)) return 0;
    u32 hash = xbp_guest_call(&call, 0x172650, 1, &scripts[row]);
    call.ecx = button;
    xbp_guest_call(&call, 0x178760, 1, &hash);
    port_log("hitz: selected main row %u at %u\n", row, xbp_frame_number());
    return 1;
}

static int hitz_row(float x, float y)
{
    static const int centers[] = {477, 444, 420, 409, 419, 443, 477};
    static const int stacked[] = {454, 427, 412, 410, 420, 442, 476};
    /* nhlhitz_online_ui puts "online" on top and closes the seven up under it (its stack.h). */
    int low = port_addon_enabled("nhlhitz_online_ui") && !xbp_net_active() && (np_live_available() || np_ui_menu_shot());
    float top = low ? 70.5f : 36, step = low ? 53 : 57.2f;
    if (y < top || y >= top + 7 * step) return -1;
    int row = (int)((y - top) / step);
    if (row < 0 || row > 6 || fabsf(x - (float)(low ? stacked : centers)[row]) > 108) return -1;
    return row;
}

static u32 hitz_pointer(u32 type, PgNativeMouse m, int *row, int *confirm)
{
    int click = (m.pressed & 1) != 0;
    if (m.pressed & 2) return HOST_PAD_B;
    if (m.wheel) return m.wheel > 0 ? HOST_PAD_UP : HOST_PAD_DOWN;
    if (type == HITZ_MAIN) {
        if (click && m.y >= 393 && m.y < 445 && m.x >= 44 && m.x < 285) return m.x < 160 ? HOST_PAD_A : HOST_PAD_RB;
        if (click || m.dx || m.dy) {
            *row = hitz_row(m.x, m.y);
            *confirm = click && *row >= 0;
        }
        return 0;
    }
    if (!click) return 0;
    if (type == HITZ_CUSTOM && m.y >= 375 && m.x > 410) return HOST_PAD_X;
    if (type == HITZ_TEAMS) {
        if (m.y >= 418) {
            if (m.x < 122) return HOST_PAD_RB;
            if (m.x < 242) return HOST_PAD_X;
            if (m.x < 383) return HOST_PAD_Y;
            return m.x < 507 ? HOST_PAD_A : HOST_PAD_B;
        }
        if (m.y < 205) return HOST_PAD_UP;
        if (m.y > 273) return HOST_PAD_DOWN;
        return HOST_PAD_X;
    }
    return HOST_PAD_A;
}
