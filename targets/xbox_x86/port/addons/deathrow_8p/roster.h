/* Local human controllers have a retail pad number. A virtual seat borrows
 * the camera of an assigned human, never the human's input history. */
enum { DR_SLOTS = 8, DR_NONE = 8 };

typedef struct DrRoster {
    u32 actors[DR_SLOTS], seats[DR_SLOTS], view, port, lead;
} DrRoster;

static int dr_roster(DrRoster *r, u32 match, u32 claimed)
{
    u32 free_seats = claimed;
    r->port = DR_NONE;
    for (u32 i = 0; i < DR_SLOTS; i++) {
        u32 actor = rd32(match + 12 + 4 * i);
        if (!xbp_ram(actor, 0xe00)) return 0;
        for (u32 j = 0; j < i; j++) if (actor == r->actors[j]) return 0;
        r->actors[i] = actor;
        r->seats[i] = DR_NONE;
        u32 h = rd32(actor + 0xdf0), active = rd32(actor + 0xdfc);
        if (!xbp_ram(h, 0xd4) || rd32(h) != 0x25654c || rd32(h + 8) != actor) return 0;
        if (active == h) {
            u32 port = rd32(h + 0x4c), view = rd32(h + 0x48);
            if (port >= 4 || !(free_seats & (1u << port)) || !xbp_ram(view, 0x28c)) return 0;
            free_seats &= ~(1u << port);
            r->seats[i] = port;
            if (port < r->port) {
                r->port = port;
                r->view = view;
                r->lead = actor;
            }
        } else if (active != rd32(actor + 0xdf4) || !xbp_ram(active, 16) ||
                   rd32(active) != 0x25658c || rd32(active + 8) != actor) return 0;
    }
    if (r->port == DR_NONE) return 0;
    /* Preserve the retail assignments including Change Player. Fill remaining
     * roster positions in home/away order, ignoring holes in the host mask. */
    u32 slot = 0;
    for (u32 seat = 0; seat < DR_SLOTS; seat++) if (free_seats & (1u << seat)) {
        while (slot < DR_SLOTS && r->seats[slot] != DR_NONE) slot++;
        if (slot == DR_SLOTS) return 0;
        r->seats[slot++] = seat;
    }
    return 1;
}
