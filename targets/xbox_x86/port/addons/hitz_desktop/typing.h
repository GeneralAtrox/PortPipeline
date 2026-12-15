/* Inline user names and the shared five-by-seven name keyboard. The editor
 * owns the alphabet, validation, text colour, persistence and transitions. */
static u32 hitz_grid;

static void hitz_keyboard(XbCpu *cpu, u32 address, void *context)
{
    (void)context;
    if (address == 0x1234e0) hitz_grid = cpu->ecx;
    else if (hitz_grid == cpu->ecx) hitz_grid = 0;
}

static u32 hitz_editor(u32 page)
{
    if (!page) return 0;
    if (rd32(page) == HITZ_TEAMS && xbp_ram(page, 0x754) && rd8(page + 0x5c4) == 2) {
        u32 field = page + 0x628;
        if (rd32(field + 4) == 4 && rd32(field + 8) == 37 && rd32(field + 12) < 4 &&
            rd32(field + 20) == 0x2c24bc && xbp_ram(rd32(field), 0x58)) return field;
    }
    /* The Advanced Options controller owns a dormant keyboard while
     * choosing a slot. Only the Rename action opens its text field. */
    if (rd32(page) == HITZ_CUSTOM) {
        if (!xbp_ram(page, 0x135) || !rd8(page + 0x134)) return 0;
        hitz_grid = page + 0x108;
    }
    if (hitz_grid && xbp_ram(hitz_grid, 44) && rd32(hitz_grid + 40) == page &&
        rd32(hitz_grid) == 5 && rd32(hitz_grid + 4) == 7 &&
        xbp_ram(rd32(hitz_grid + 12), 35 * 24)) return hitz_grid;
    return 0;
}

static void hitz_inline(XbCpu *cpu, u32 field, unsigned key, HostPad *pad)
{
    XbCpu call = *cpu;
    call.ecx = field;
    u32 cursor = rd32(field + 12);
    if (key == '\n' || key == '\r') pad->buttons |= HOST_PAD_X;
    else if (key == 27) pad->buttons |= HOST_PAD_B;
    else if (key == '\b') {
        if (cursor == 3 && rd32(field + 16) != 36) {
            u32 delta = 36 - rd32(field + 16);
            xbp_guest_call(&call, 0x128840, 1, &delta);
        } else if (cursor) xbp_guest_call(&call, 0x1288b0, 0, NULL);
    } else {
        const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_";
        const char *letter = strchr(alphabet, (int)key);
        if (!letter || (cursor == 3 && rd32(field + 16) != 36)) return;
        u32 delta = (u32)(letter - alphabet) - rd32(field + 16);
        xbp_guest_call(&call, 0x128840, 1, &delta);
        if (cursor < 3) {
            call.ecx = field;
            xbp_guest_call(&call, 0x128880, 0, NULL);
        }
    }
}

static unsigned hitz_cell(float x, float y)
{
    if (x < 76 || x >= 286 || y < 192 || y >= 342) return 0;
    unsigned row = (unsigned)((y - 192) / 30);
    unsigned col = (unsigned)((x - 76) / 30);
    if (row == 4) return col < 2 ? '\b' : col < 5 ? ' ' : '\n';
    return (u8)"ABCDEFGHIJKLMNOPQRSTUVWXYZ.!"[row * 7 + col];
}

/* Select the same cell as the d-pad, then let A reach the owning screen.
 * @ and # are the game's delete and done keys, never printable input. */
static void hitz_grid_key(u32 field, unsigned key, HostPad *pad)
{
    if (key == 27) {
        pad->buttons |= HOST_PAD_B;
        return;
    }
    if (key == '@' || key == '#') return;
    if (key == '\b') key = '@';
    if (key == '\n' || key == '\r') key = '#';
    u32 cells = rd32(field + 12);
    for (u32 i = 0; i < 35; ++i) {
        u32 cell = cells + 24 * i;
        if (rd8(cell + 4) != key || !rd32(cell)) continue;
        wr32(field + 8, cell);
        pad->buttons |= HOST_PAD_A;
        break;
    }
}

/* Serialize pasted text and control keys, with a release between A edges.
 * The tape records each delivered key, never a pointer to a host queue. */
static unsigned hitz_next_key(u32 field)
{
    static u32 previous, next;
    static char pending[256];
    static unsigned count;
    if (previous != field) {
        previous = field;
        count = next = 0;
    }
    if (xbp_local.modal) return 0; /* a screen over the game owns the keyboard */
    pg_native_text(field != 0);
    if (!field) return 0;
    int n = pg_native_text_take(pending + count, (int)sizeof pending - (int)count);
    count += (unsigned)n;
    if (!count || xbp_frame_number() < next) return 0;
    unsigned key = (u8)pending[0];
    memmove(pending, pending + 1, --count);
    next = xbp_frame_number() + (field == hitz_grid ? 4u : 2u);
    return key >= 'a' && key <= 'z' ? key - 'a' + 'A' : key;
}
