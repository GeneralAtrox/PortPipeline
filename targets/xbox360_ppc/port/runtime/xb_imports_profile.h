/* xb_imports.c, the imports of XAM, the console's system library (one translation unit with it, for its helpers; here for the 400-line cap) */
/* With no network: the error the NetDll answers below leave for WSAGetLastError, and a once-per-ordinal log (ordinals below 32) */
static __declspec(thread) u32 s_nonet_error;
static int ord_once(u32 *said, u32 ord) { u32 bit = 1u << (ord & 31u); if (*said & bit) return 0; *said |= bit; return 1; }
/* System notifications. Each listener keeps its own queue of those posted in its areas (a bit per area, id >> 25), as the console gives every
 * listener its own copy: one shared queue let whichever of Too Human's six listeners read first take a note meant for another. A listener's host
 * event stays set while its queue holds something. A game waits on one with its own events (Too Human: 82ec66d8 on the thread 82d42b78, the
 * listener of mask 0x20 and two events) */
#define NOTE_Q 16u
static struct { u32 token, mask, q[NOTE_Q][2]; unsigned rd, wr; } s_listen[8];
static unsigned s_listen_n;
static int s_note_startup;
static SRWLOCK s_note_lock = SRWLOCK_INIT;

static void note_to(unsigned k, u32 id, u32 param)   /* under s_note_lock */
{
    if (s_listen[k].wr - s_listen[k].rd >= NOTE_Q) { port_log("notification %08x (%08x) dropped: listener %u's queue is full\n", id, param, k); return; }
    s_listen[k].q[s_listen[k].wr % NOTE_Q][0] = id;
    s_listen[k].q[s_listen[k].wr % NOTE_Q][1] = param;
    s_listen[k].wr++;
    WS_SIGNAL(host_handle(s_listen[k].token));
    SetEvent(host_handle(s_listen[k].token));
}

static u32 listener_new(u32 mask)
{
    u32 t = handle_new(CreateEventA(NULL, TRUE, FALSE, NULL));
    unsigned k;
    AcquireSRWLockExclusive(&s_note_lock);
    if (s_listen_n >= 8) xb_stop("out_of_memory", "notification listeners", s_listen_n);
    k = s_listen_n++;
    s_listen[k].token = t, s_listen[k].mask = mask, s_listen[k].rd = s_listen[k].wr = 0;
    /* The console's start-up notes, to the first listener of the system area (mask bit 0): the system interface shown and gone (XN_SYS_UI, id 9,
     * 1 then 0), and the sign-in state twice (XN_SYS_SIGNINCHANGED, id 0xA, the signed-in users' mask: user 0's local profile, as 528 and 551
     * answer). Too Human never asks 528 or 551 in its front end; it learns the sign-in from these, and without them its main menu's Create
     * Character and Online Multiplayer answer "CANNOT SAVE: not signed-in" */
    if (!s_note_startup && (mask & 1u)) {
        s_note_startup = 1;
        note_to(k, 9, 1), note_to(k, 9, 0), note_to(k, 0xA, 1), note_to(k, 0xA, 1);
        port_log("import xam#650 listener %u (mask %08x): the start-up notes posted (system interface 1, 0; sign-in mask 1, twice)\n", k, mask);
    }
    /* XN_LIVE_CONNECTIONCHANGED carries a logon status, not S_OK.
     * Too Human 82827aa8 sets its connected flag only on this value. */
    if ((mask & 2u) && xb_net_enabled()) note_to(k, 0x02000001u, 0x001510f0u);
    ReleaseSRWLockExclusive(&s_note_lock);
    return t;
}

static void note_broadcast(u32 id, u32 param)   /* under s_note_lock */
{
    unsigned k;
    for (k = 0; k < s_listen_n; k++)
        if (s_listen[k].mask & (1u << (id >> 25))) note_to(k, id, param);
}

static void note_post(u32 id, u32 param)
{
    AcquireSRWLockExclusive(&s_note_lock);
    note_broadcast(id, param);
    ReleaseSRWLockExclusive(&s_note_lock);
}

static int s_storage_ui_open;
static u32 s_storage_ui_opened_at;

void xb_net_ui_open(void)
{
    AcquireSRWLockExclusive(&s_note_lock);
    if (!s_storage_ui_open) note_broadcast(9, 1);   /* XN_SYS_UI */
    s_storage_ui_open = 1;
    s_storage_ui_opened_at = xb_frame_number();
    ReleaseSRWLockExclusive(&s_note_lock);
}

/* A title can drain its notifications in one update. Give it time to observe the selector as open before reporting it closed.
 * Full Auto's sign-in scene (820e6cb8) arms its transition only when an update sees the system UI open. */
void xb_xam_ui_tick(u32 frame)
{
    AcquireSRWLockExclusive(&s_note_lock);
    if (s_storage_ui_open && frame - s_storage_ui_opened_at >= 6u) {
        s_storage_ui_open = 0;
        note_broadcast(9, 0);
    }
    ReleaseSRWLockExclusive(&s_note_lock);
}

/* XNotifyGetNext's body: the oldest note in the listener's queue (the oldest of id `want` when it is not 0, the others kept in order); 0 when
 * there is none. The listener's event is reset once its queue is empty */
static int note_next(u32 token, u32 want, u32 *id, u32 *param)
{
    unsigned k, i, j;
    int got = 0;
    AcquireSRWLockExclusive(&s_note_lock);
    for (k = 0; k < s_listen_n && s_listen[k].token != token; k++) {}
    if (k < s_listen_n) {
        for (i = s_listen[k].rd; i != s_listen[k].wr && want && s_listen[k].q[i % NOTE_Q][0] != want; i++) {}
        if (i != s_listen[k].wr) {
            *id = s_listen[k].q[i % NOTE_Q][0], *param = s_listen[k].q[i % NOTE_Q][1];
            for (j = i; j != s_listen[k].rd; j--) s_listen[k].q[j % NOTE_Q][0] = s_listen[k].q[(j - 1) % NOTE_Q][0], s_listen[k].q[j % NOTE_Q][1] = s_listen[k].q[(j - 1) % NOTE_Q][1];
            s_listen[k].rd++;
            got = 1;
        }
        if (s_listen[k].rd == s_listen[k].wr) ResetEvent(host_handle(token));
    }
    ReleaseSRWLockExclusive(&s_note_lock);
    return got;
}
static int xam_profile(const XbImp *imp, const TcArgs *a, u64 *r3, f64 *f1)
{
    (void)f1;
    (void)imp;
    switch (imp->ord) {
    case 416:     /* XamEnableInactivityProcessing */
    case 417:     /* XamResetInactivity: the host has no console inactivity timer. */
        return no_effect(imp, r3);
    case 3:       /* NetDll_socket(1, family, type, protocol): first stop in Too Human, 82d17800 under 8276a398, a VDP socket for a thread it never checks. With no network every socket call fails. The set: bind, ioctlsocket, closesocket follow it */
        s_nonet_error = 0x2742u;   /* WSAENETDOWN */
        *r3 = XB_STATUS(0xFFFFFFFFu);
        return 1;
    case 4: case 5: case 6: case 7: case 8: case 9: case 10: case 11: case 12: case 13: case 14:
    case 18: case 19: case 20: case 21: case 22: case 23: case 24: case 25: {
                  /* closesocket, shutdown, ioctlsocket, setsockopt, getsockopt, getsockname, getpeername, bind, connect, listen, accept, recv, WSARecv,
                   * recvfrom, WSARecvFrom, send, WSASend, sendto, WSASendTo (1, socket, ...): socket 3 gave none, so each is SOCKET_ERROR with
                   * WSAENOTSOCK, as the console answers an invalid socket. Too Human: recvfrom (#20) on socket ffffffff from its network thread
                   * once user 0 is signed in (r6 0x4fd bytes), its first stop after the sign-in notes */
        static u32 said;
        if (ord_once(&said, imp->ord)) port_log("import xam#%u NetDll on socket %08x: no network, so no socket: SOCKET_ERROR, WSAENOTSOCK\n", imp->ord, (u32)a->r[1]);
        s_nonet_error = 0x2736u;   /* WSAENOTSOCK */
        *r3 = XB_STATUS(0xFFFFFFFFu);
        return 1;
    }
    case 15: {    /* NetDll_select(caller, nfds, read, write, except, timeout). The offline kit has no sockets. */
        int populated = 0;
        for (unsigned i = 2; i <= 4; ++i) {
            u32 set = tc_port_address((u32)a->r[i]);
            if (!set) continue;
            if (!xb_mem_readable(set, 4u)) {
                s_nonet_error = 0x271eu;   /* WSAEFAULT */
                *r3 = XB_STATUS(0xFFFFFFFFu);
                return 1;
            }
            populated |= rd32(set) != 0;
        }
        s_nonet_error = populated ? 0x2736u : 0x2726u;   /* WSAENOTSOCK or WSAEINVAL for three empty sets */
        *r3 = XB_STATUS(0xFFFFFFFFu);
        return 1;
    }
    case 27:      /* WSAGetLastError() returns this thread's last socket error. */
        *r3 = s_nonet_error;
        return 1;
    case 28:      /* WSASetLastError(error) */
        s_nonet_error = (u32)a->r[0];
        *r3 = 0;
        return 1;
    case 73:      /* NetDll_XNetGetTitleXnAddr(1, XNADDR *): first stop in Too Human, 82d17738 under 8276a398. An empty address and XNET_GET_XNADDR_NONE: no network */
        memset((u8 *)tc_base + (u32)a->r[1], 0, 36);
        *r3 = 1;
        return 1;
    case 75:      /* NetDll_XNetGetEthernetLinkStatus(caller): zero has no XNET_ETHERNET_LINK_ACTIVE bit. */
        *r3 = 0;
        return 1;
    case 64:      /* NetDll_XNetXnAddrToMachineId(1, XNADDR *, u64 *id): first stop in Too Human, 82d17698 under 8276a398, the empty address of case 73. Id 0 and WSAEINVAL */
        wr64((u32)a->r[2], 0);
        *r3 = 0x2726;
        return 1;
    case 537:     /* XamUserReadProfileSettings(title, user, xuid count, xuids, count, ids, u32 *size, buffer, overlapped): first stop 82d21c48, r3 fffe07d1 (the dashboard's settings), r4 0xff,
                   * 3 ids, buffer 0: asks the size, and any answer but 0x7a fails that voice engine's creation. 82d20e80 then reads, and on an error keeps its defaults (0x26404):
                   * the port has no profile, so it says so. The size is the header of 8 and 40 for each setting, the kernel's record. Another title's settings stop */
        if ((u32)a->r[0] == 0xFFFE07D1u) {
            if ((u32)a->r[7]) { *r3 = 0x490u; return 1; }
            wr32((u32)a->r[6], 8u + 40u * (u32)a->r[4]);
            *r3 = 0x7Au;
            return 1;
        }
        /* The game's own settings (title 0 is the running title): Too Human's first stop 82d18e98 under 828fc420, pressing START on the title.
         * Initialize each record with fresh profile defaults before loading the local user's saved binary slots: source 0 (no
         * value), its id and user, its type and a zero value; the controller vibration default (3, on) is source 1. The record, 40 bytes:
         * source, pad, user index (or xuid) at +8, id at +16, the data (type byte, then an 8-byte value at +8) at +24; the header is the count
         * and a pointer to the records; a string or binary setting's room (the id's size field) follows the records, empty. */
        {
            u32 title = (u32)a->r[0], user = (u32)a->r[1], nx = (u32)a->r[2], xuids = (u32)a->r[3], n = (u32)a->r[4], ids = (u32)a->r[5];
            u32 psize = (u32)a->r[6], buf = (u32)a->r[7], ov = (u32)a->s[0], need = 8, extra, i;
            static int said;
            /* Live reads (e.g. Soulcalibur IV's roster) name remote XUIDs.
             * Return fresh records for each, never the local user's stored data. */
            u32 users = nx ? nx : 1;
            if (title != 0 || (!nx && user != 0)) return 0;
            if (!n || n > 32 || users > 16 || !psize || !ids ||
                !xb_mem_readable(psize,4) || !xb_mem_readable(ids,4*n) ||
                (nx && (!xuids || !xb_mem_readable(xuids,8*nx)))) {
                *r3 = ERROR_INVALID_PARAMETER;
                return 1;
            }
            if (nx && !xb_net_enabled() && (nx != 1 || !xb_profile_id(rd64(xuids)))) return 0;
            for (i = 0; i < n; i++) {
                u32 id = rd32(ids + 4 * i), type = id >> 28;
                need += users * (40u + (type == 4 || type == 6 ? (id >> 16) & 0xFFFu : 0));
            }
            if (said < 8) {
                said++;
                port_log("import xam#537 XamUserReadProfileSettings title %08x user %u, %u XUIDs, %u ids:", title, user, nx, n);
                for (i = 0; i < n; i++) port_log(" %08x", rd32(ids + 4 * i));
                port_log("; buffer %08x of %u, need %u%s\n", buf, rd32(psize), need, buf && rd32(psize) >= need ? ": fresh profile defaults" : ": asks the size");
            }
            if (!buf || rd32(psize) < need) { wr32(psize, need); *r3 = 0x7Au; return 1; }   /* ERROR_INSUFFICIENT_BUFFER with the size */
            if (!xb_mem_readable(buf,need)) { *r3 = ERROR_INVALID_PARAMETER; return 1; }
            memset(tc_base + buf, 0, need);
            wr32(buf, users*n);
            wr32(buf + 4, buf + 8);
            for (i = 0, extra = buf + 8 + 40u * users*n; i < users*n; i++) {
                u32 id = rd32(ids + 4 * (i%n)), type = id >> 28, s = buf + 8 + 40u * i;
                if (nx) wr64(s + 8, rd64(xuids + 8*(i/n)));
                else wr32(s + 8, user);
                wr32(s + 16, id);
                wr8(s + 24, (u8)type);
                if (type == 4 || type == 6) { wr32(s + 32, 0); wr32(s + 36, extra); extra += (id >> 16) & 0xFFFu; }
                if (!nx && type == 6) xb_profile_load(s);
                if (id == 0x10040003u) { wr32(s, 1); wr32(s + 32, 3); }   /* XPROFILE_OPTION_CONTROLLER_VIBRATION: on, the console's default */
            }
            *r3 = xb_overlapped_finish(ov, 0, 0);
            return 1;
        }
    }
    return 0;
}
