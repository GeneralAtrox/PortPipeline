/* Game thread only. Keep focus on an endpoint across background sorts. */
enum { DRO_PORT = 27800, DRO_ROWS = 8, DRO_FIRST = 183, DRO_PITCH = 28 };
#define DRO_GAME "deathrow-xbox"
static struct {
    int open, staged, row, top, count, released, boot;
    u32 held, page, rtts[NP_MAX_PLAYERS];
    u64 probe_at;
    NpMatchRoom rooms[NP_MATCH_ROOMS];
    NpProbe *probe;
    int ping[NP_MATCH_ROOMS];
    char name[34], id[17];
    const char *message;
    NpSession *host;
    u64 start_at;
    NpNativeStatus status;
} dro;

static int dro_taken(u32 seats)
{
    int count = 0;
    for (u32 mask = seats & 15; mask; mask &= mask - 1) ++count;
    return count;
}

static void dro_end_scan(void)
{
    np_match_close();
    np_probe_close(dro.probe);
    dro.probe = NULL;
    dro.probe_at = 0;
    dro.count = dro.top = dro.row = 0;
}

static void dro_close(void)
{
    dro_end_scan();
    if (dro.staged) np_match_unlist();
    dro.open = dro.staged = xbp_local.modal = 0;
    dro.message = NULL;
}

static void dro_focus(int row)
{
    dro.row = row;
    if (row <= dro.top) dro.top = row ? row - 1 : 0;
    if (row > dro.top + DRO_ROWS) dro.top = row - DRO_ROWS;
}

static int dro_scan(void)
{
    u8 digest[NET_DIGEST];
    NpMatchRoom focus = {0};
    if (dro.row) focus = dro.rooms[dro.row - 1];
    np_match_digest(np_ui_config(), 1, digest);
    NpMatchRoom list[NP_MATCH_ROOMS];
    int n = np_match_rooms(DRO_GAME, digest, DRO_PORT, NULL, NULL, list, NP_MATCH_ROOMS);
    int found = !dro.row, changed = n != dro.count;
    for (int i = 0; i < n; ++i) {
        if (strcmp(list[i].join, dro.rooms[i].join)) changed = 1;
        int same = focus.nonce ? focus.nonce == list[i].nonce :
                   focus.id[0] ? !strcmp(focus.id, list[i].id) : !strcmp(focus.join, list[i].join);
        if (!found && same) dro_focus(i + 1), found = 1;
        if (list[i].listed && (strncmp(list[i].name, "DRW-", 4) || strlen(list[i].name) != 8 ||
            strspn(list[i].name + 4, "0123456789ABCDEF") != 4))
            sprintf_s(list[i].name, sizeof list[i].name, "BLITZ ROOM %d", i + 1);
        dro.rooms[i] = list[i];
    }
    dro.count = n;
    if (!found) dro_focus(0), dro.message = "ROOM CLOSED";
    if (dro.top > n - DRO_ROWS) dro.top = n > DRO_ROWS ? n - DRO_ROWS : 0;
    u64 now = GetTickCount64();
    if (n && !dro.probe) dro.probe = np_probe_open();
    if (changed || now >= dro.probe_at) {
        for (int i = 0; i < n; ++i) {
            if (changed) dro.ping[i] = -1;
            np_probe_send(dro.probe, i, dro.rooms[i].join);
        }
        dro.probe_at = now + 2500;
    }
    np_probe_poll(dro.probe, dro.ping, n);
    return found;
}

/* np_native_start seals an empty setup. Hold the host here so the
 * private Xbox disk can be seeded before adoption. Guests still use
 * the native join path and its normal late-join catch-up. */
static void dro_leave_host(void)
{
    if (!dro.host) return;
    np_leave(dro.host, 150);
    np_close(dro.host, 0);
    dro.host = NULL;
    dro.start_at = 0;
    host_online_match(0, NULL);
}

static int dro_stage(u32 press)
{
    NpNativeStatus *st = &dro.status;
    if (dro.host) {
        np_service(dro.host);
        if (np_end(dro.host)) dro_leave_host();
        else if (dro.start_at && GetTickCount64() >= dro.start_at) {
            np_mark_live(dro.host);
            np_ui_adopt(dro.host, 0);
            dro.host = NULL;
            dro.start_at = 0;
            host_online_match(1, "hosting");
            return -1;
        }
    }
    if (dro.host) {
        *st = (NpNativeStatus){0};
        st->phase = dro.start_at ? NP_NATIVE_STARTING : NP_NATIVE_HOSTING;
        st->seats = np_lobby_seats(dro.host);
        st->reach = np_join_code(dro.host, st->code, sizeof st->code);
        np_lobby_rtts(dro.host, dro.rtts);
    } else {
        np_native_status(st);
        np_native_rtts(dro.rtts);
    }
    if (st->phase == NP_NATIVE_STARTING || st->phase == NP_NATIVE_LIVE) return -1;
    if (st->phase == NP_NATIVE_OFF || (press & (HOST_PAD_B | HOST_PAD_BACK))) {
        np_match_unlist();
        dro_leave_host();
        np_native_leave();
        dro.staged = 0;
        dro.message = st->phase == NP_NATIVE_OFF ? "ROOM CLOSED" : NULL;
        return dro.message ? 5 : 3;
    }
    if (st->phase == NP_NATIVE_JOINING) {
        if (!st->linked && dro.id[0] && st->code[0]) np_match_guest(dro.id, st->code);
        return -1;
    }
    if (press & (HOST_PAD_START | HOST_PAD_A)) {
        np_match_unlist();
        if (!dro.host || !dro_seal(dro.host)) {
            dro.message = "CANNOT SHARE CAMPAIGN";
            return 5;
        }
        dro.start_at = GetTickCount64() + 1500;
        st->phase = NP_NATIVE_STARTING;
        return 2;
    }
    if (g_gfx.headless) return -1; /* Never list a windowless test room. */
    u8 digest[NET_DIGEST];
    char signal[96];
    np_match_digest(np_ui_config(), 1, digest);
    if (np_match_host(DRO_GAME, digest, dro.name, dro_taken(st->seats), 4,
                      st->code, st->reach, signal, sizeof signal)) np_punch(dro.host, signal);
    return -1;
}

static int dro_step(HostPad pad)
{
    u32 held = pad.buttons;
    if (pad.y < -60) held |= HOST_PAD_UP;
    if (pad.y > 60) held |= HOST_PAD_DOWN;
    u32 press = held & ~dro.held;
    dro.held = held;
    if (!dro.released) {
        if (held & (HOST_PAD_A | HOST_PAD_START | HOST_PAD_B)) return -1;
        dro.released = 1;
        press = 0;
    }
    PgNativeMouse m = {0};
    if (pg_native_mouse(&m) && m.captured) {
        if (m.pressed & 2) press |= HOST_PAD_B;
        if (m.wheel) press |= m.wheel > 0 ? HOST_PAD_UP : HOST_PAD_DOWN;
        if (m.pressed & 1) {
            if (m.y >= 430 && m.x < 160) press |= HOST_PAD_B;
            else if (dro.staged && m.y >= 430 && m.x >= 430) press |= HOST_PAD_START;
            else if (!dro.staged && m.y >= 430 && m.x >= 220 && m.x < 350) press |= HOST_PAD_Y;
            else if (!dro.staged && m.y >= 430 && m.x >= 440) press |= HOST_PAD_A;
            else if (!dro.staged && m.x >= 44 && m.x < 596) {
                int row = dro.top + 1 + ((int)m.y - DRO_FIRST) / DRO_PITCH;
                if (m.y >= 93 && m.y < 131) dro_focus(0), press |= HOST_PAD_A;
                else if (m.y >= DRO_FIRST && row <= dro.count && row <= dro.top + DRO_ROWS)
                    dro_focus(row), press |= HOST_PAD_A;
            }
        }
    }
    if (dro.staged) return dro_stage(press);
    if (press & (HOST_PAD_B | HOST_PAD_BACK)) {
        dro_close();
        return 3;
    }
    if (press & HOST_PAD_Y) {
        dro_end_scan();
        dro.message = NULL;
        return 1;
    }
    if (!g_gfx.headless && !dro_scan()) return 5;
    if (press & (HOST_PAD_UP | HOST_PAD_DOWN)) {
        int next = dro.row + (press & HOST_PAD_UP ? -1 : 1);
        if (next < 0 || next > dro.count) return 5;
        dro_focus(next);
        dro.message = NULL;
        return 0;
    }
    if (!(press & (HOST_PAD_A | HOST_PAD_START))) return -1;
    if (!dro.row) {
        np_match_name("DRW", dro.name, sizeof dro.name);
        dro.id[0] = 0;
        dro.host = np_ui_start(NULL, DRO_PORT, 2, !g_gfx.headless);
        if (!dro.host) {
            dro.message = "COULD NOT HOST ROOM";
            return 5;
        }
        np_mark_live(NULL);
        host_online_match(1, "hosting");
    } else {
        const NpMatchRoom *room = &dro.rooms[dro.row - 1];
        if (room->max && room->used >= room->max) {
            dro.message = "ROOM FULL";
            return 5;
        }
        strcpy_s(dro.id, sizeof dro.id, room->id);
        strcpy_s(dro.name, sizeof dro.name, room->name);
        if (!np_native_join(room->join, DRO_PORT, 0)) {
            dro.message = "COULD NOT JOIN ROOM";
            return 5;
        }
    }
    dro_end_scan();
    dro.staged = 1;
    dro.message = NULL;
    dro_stage(0);
    return 2;
}
