/* One room list from two finders: the lobby (public rooms and the friends key's) and LAN/VPN discovery. A room both
 * know is listed once, under its code. Best first: room left, then known to match (the lobby only lists rooms of this
 * build, mods and disc), then the shortest answer. */
enum { PCO_ROOMS = 32 };
typedef struct PcoRoom {
    char name[34], join[96], id[17], lan[32];
    int used, max, listed, friends, ping; /* ping -1 no answer; max 0: seats not known */
} PcoRoom;
static struct {
    NpDiscovery *scan;
    NpProbe *probe;
    PcoRoom room[PCO_ROOMS];
    int count, announced;
    char asked[PCO_ROOMS][96]; /* the probe's slots */
    int ms[PCO_ROOMS];
    u64 ask_at;
} pco_net;

/* The lobby lists rooms by one digest, so it mixes everything a join compares: disc, executable and add-ons. */
static void pco_digest(u8 out[NET_DIGEST])
{
    const NpConfig *c = np_ui_config();
    u8 all[3 * NET_DIGEST];
    char hex[65] = {0};
    memcpy(all, c->digest, NET_DIGEST);
    memcpy(all + NET_DIGEST, c->code_digest, NET_DIGEST);
    memcpy(all + 2 * NET_DIGEST, c->mod_digest, NET_DIGEST);
    xbp_sha256(all, sizeof all, hex);
    for (int i = 0; i < NET_DIGEST; i++) {
        unsigned v = 0;
        sscanf_s(hex + 2 * i, "%2x", &v);
        out[i] = (u8)v;
    }
}

static void pco_lobby_address(void) { np_lobby_set_url(strcmp(pco.lobby, "off") ? pco.lobby : ""); }

static void pco_rooms_close(void)
{
    np_lobby_browse_stop();
    if (pco_net.scan) np_discover_close(pco_net.scan);
    if (pco_net.probe) np_probe_close(pco_net.probe);
    pco_net.scan = NULL;
    pco_net.probe = NULL;
    pco_net.count = 0;
    memset(pco_net.asked, 0, sizeof pco_net.asked);
}

static void pco_code_lan(const char *code, char *out, size_t cap)
{
    NpCode c;
    out[0] = 0;
    if (!np_code_decode(code, &c)) return;
    const u8 *ip = (const u8 *)&c.lan.ip, *port = (const u8 *)&c.lan.port;
    snprintf(out, cap, "%u.%u.%u.%u:%u", ip[0], ip[1], ip[2], ip[3], (unsigned)port[0] << 8 | port[1]);
}

static int pco_ping_of(const char *join, int ask)
{
    int free_slot = -1;
    for (int i = 0; i < PCO_ROOMS; i++) {
        if (!strcmp(pco_net.asked[i], join)) {
            if (ask) np_probe_send(pco_net.probe, i, join);
            return pco_net.ms[i];
        }
        if (free_slot < 0 && !pco_net.asked[i][0]) free_slot = i;
    }
    if (free_slot >= 0) {
        snprintf(pco_net.asked[free_slot], sizeof pco_net.asked[0], "%s", join);
        pco_net.ms[free_slot] = -1;
        np_probe_send(pco_net.probe, free_slot, join);
    }
    return -1;
}

static int pco_room_order(const void *a, const void *b)
{
    const PcoRoom *x = a, *y = b;
    int full_x = x->max && x->used >= x->max, full_y = y->max && y->used >= y->max;
    if (full_x != full_y) return full_x - full_y;
    if (x->listed != y->listed) return y->listed - x->listed;
    int px = x->ping < 0 ? 100000 : x->ping, py = y->ping < 0 ? 100000 : y->ping;
    return px != py ? px - py : strcmp(x->name, y->name);
}

static void pco_rooms_gather(void)
{
    static NpLobbyRoom listed[NP_LOBBY_ROOMS];
    static NpRoom near_rooms[PCO_ROOMS];
    u8 digest[NET_DIGEST];
    int count = 0;
    pco_lobby_address();
    pco_digest(digest);
    np_lobby_browse_start(PCO_GAME_ID, digest, pco.friends);
    if (!pco_net.scan) pco_net.scan = np_discover_open(pco.port, 0);
    if (!pco_net.probe) pco_net.probe = np_probe_open();
    int ask = GetTickCount64() >= pco_net.ask_at;
    if (ask) pco_net.ask_at = GetTickCount64() + 1000;
    np_probe_poll(pco_net.probe, pco_net.ms, PCO_ROOMS);
    int found = np_lobby_browse_poll(listed, NP_LOBBY_ROOMS);
    for (int i = 0; i < found && count < PCO_ROOMS; i++) {
        PcoRoom *r = &pco_net.room[count];
        memset(r, 0, sizeof *r);
        snprintf(r->name, sizeof r->name, "%s", listed[i].host);
        snprintf(r->join, sizeof r->join, "%s", listed[i].code);
        snprintf(r->id, sizeof r->id, "%s", listed[i].id);
        pco_code_lan(r->join, r->lan, sizeof r->lan);
        r->used = listed[i].seats_used, r->max = listed[i].seats_max;
        r->listed = 1, r->friends = listed[i].friends;
        count++;
    }
    found = np_discover_poll(pco_net.scan, near_rooms, PCO_ROOMS);
    for (int i = 0; i < found && count < PCO_ROOMS; i++) {
        int known = 0;
        if (strcmp(near_rooms[i].game, port_console.game ? port_console.game : "")) continue;
        for (int k = 0; k < count; k++) known |= !strcmp(pco_net.room[k].lan, near_rooms[i].address);
        if (known) continue;
        PcoRoom *r = &pco_net.room[count++];
        memset(r, 0, sizeof *r);
        snprintf(r->name, sizeof r->name, "%s", near_rooms[i].address);
        snprintf(r->join, sizeof r->join, "%s", near_rooms[i].address);
        snprintf(r->lan, sizeof r->lan, "%s", near_rooms[i].address);
    }
    for (int i = 0; i < count; i++) pco_net.room[i].ping = pco_ping_of(pco_net.room[i].join, ask);
    qsort(pco_net.room, (size_t)count, sizeof pco_net.room[0], pco_room_order);
    pco_net.count = count;
}

/* The list re-sorts as answers come in: the highlight stays on its room, or on EXIT. Row 0 is HOST ROOM. */
static void pco_rooms_follow(int *row)
{
    char on[sizeof pco_net.room[0].join] = "";
    int at = *row - PCO_ACTIONS, exit_row = at >= 0 && at == pco_net.count;
    if (at >= 0 && at < pco_net.count) snprintf(on, sizeof on, "%s", pco_net.room[at].join);
    pco_rooms_gather();
    if (exit_row) *row = PCO_ACTIONS + pco_net.count;
    for (int i = 0; *on && i < pco_net.count; i++)
        if (!strcmp(pco_net.room[i].join, on)) *row = PCO_ACTIONS + i;
}

/* A host, each tick: list the room while it can be reached from outside, and answer guests' return codes. */
static void pco_host_listing(const NpNativeStatus *st, int players)
{
    u8 digest[NET_DIGEST];
    char code[NP_LOBBY_CODE];
    if (pco.visibility == PCO_LAN || st->phase != NP_NATIVE_HOSTING) {
        if (pco_net.announced) np_lobby_leave(), pco_net.announced = 0;
        return;
    }
    pco_lobby_address();
    if (st->reach != 2) return;
    pco_digest(digest);
    np_lobby_announce(PCO_GAME_ID, digest, pco.name, players, 4, st->code,
                      pco.visibility == PCO_FRIENDS ? pco.friends : NULL);
    pco_net.announced = 1;
    if (np_lobby_poll_signal(code, sizeof code)) np_native_punch(code);
}
