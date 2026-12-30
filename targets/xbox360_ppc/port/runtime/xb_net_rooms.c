/* Only the frame thread starts and pumps sessions. Address translation
 * installs a loopback route immediately, even before the next frame. */
#include "xb_net_internal.h"
#include "port_addon.h"
#include "save_state.h"
#include "rewind.h"
#include "xb_rate.h"

static SRWLOCK control = SRWLOCK_INIT;
static NpSession *active, *retired;
static NpMatchRoom target;
static u32 selected;
static int ready, signalled;
static char game_id[32];
static u8 digest[NET_DIGEST];
static SOCKET reservation = INVALID_SOCKET;
static NpGame game;
static NpConfig config;
static u32 tick;
static ULONGLONG retry, probe_until;
static u8 probe_kid[8];
static int host;

static int pack(void *ctx, u8 bucket, int full, void *out, u32 capacity)
{
    (void)ctx; (void)bucket; (void)full;
    if (capacity < sizeof(XbAdvert)) return -1;
    AcquireSRWLockShared(&xb_room_lock);
    memcpy(out,host ? &xb_host : &xb_remote,sizeof(XbAdvert));
    ReleaseSRWLockShared(&xb_room_lock);
    return sizeof(XbAdvert);
}

static void unpack(void *ctx, u8 bucket, const void *data, u32 size)
{
    (void)ctx; (void)bucket;
    XbAdvert ad;
    if (host || size != sizeof ad) return;
    memcpy(&ad,data,sizeof ad);
    if (ad.room.nctx > 16 || ad.room.nprop > 16 || ad.size > XB_QOS_MAX) return;
    AcquireSRWLockExclusive(&xb_room_lock);
    xb_remote = ad;
    ReleaseSRWLockExclusive(&xb_room_lock);
    /* A browser join is already in progress. Never synthesize an invite. */
}

static const PortAddonNetOps ops = {
    .bucket_count = 1, .reconcile_every = 15,
    .bucket_pack = pack, .bucket_unpack = unpack, .client_apply = xb_tunnel_receive
};

static void log_line(void *ctx, const char *line)
{
    (void)ctx;
    port_log("XNet: %s\n",line);
}

static const char *slug(void)
{
    switch (xb_title) {
    case 0x4d5307d2: return "kameo-x360";
    case 0x4d5307f2: return "vivapinata-x360";
    case 0x4d5307de: return "toohuman-x360";
    case 0x4e4d07e0: return "soulcaliburiv-x360";
    case 0x534507d5: return "fullauto-x360";
    }
    return NULL;
}

static void unreserve(void)
{
    if (reservation != INVALID_SOCKET) closesocket(reservation);
    reservation = INVALID_SOCKET;
}

/* Reserve the normal port from boot, so a second local profile is
 * distinct before either instance has opened a session. */
static int reserve(void)
{
    struct sockaddr_in addr = {0};
    int n = sizeof addr;
    reservation = socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);
    if (reservation == INVALID_SOCKET) return 0;
    addr.sin_family = AF_INET;
    addr.sin_port = htons(XB_NP_PORT);
    if (!bind(reservation,(struct sockaddr *)&addr,n)) return 0;
    int collision = WSAGetLastError() == WSAEADDRINUSE;
    addr.sin_port = 0;
    if (!collision || bind(reservation,(struct sockaddr *)&addr,n) ||
        getsockname(reservation,(struct sockaddr *)&addr,&n)) {
        unreserve();
        return 0;
    }
    config.port = ntohs(addr.sin_port);
    config.advertise = 0;
    return 1;
}

int xb_rooms_init(void)
{
    if (slug()) snprintf(game_id,sizeof game_id,"%s",slug());
    else snprintf(game_id,sizeof game_id,"x360-%08x",xb_title);
    game.players = xb_title == 0x4d5307f2 || xb_title == 0x534507d5 ? 4 :
                   xb_title == 0x4d5307d2 || xb_title == 0x4d5307de || xb_title == 0x4e4d07e0 ? 2 : NP_MAX_PLAYERS;
    game.input_size = 1;
    game.addon = &ops;
    game.log = log_line;
    config.port = XB_NP_PORT;
    config.advertise = 1;
    config.internet = 1;
    config.probe_reply = xb_advert_reply;
    config.pred_max = -1;
    u32 identity[] = {xb_title,save_state_this_build(),port_addons_net_mask()};
    memcpy(config.digest,identity,sizeof identity);
    config.sim_hz = xb_target_hz();
    if (port_console.native_c_digest)
        memcpy(config.native_c_digest, port_console.native_c_digest, NET_DIGEST);
    np_match_digest(&config,1,digest);
    return reserve();
}

static void close_room(void)
{
    xb_tunnel_set(NULL);
    np_lobby_leave();
    np_lobby_flush(500);
    /* np_start installs a thread-local np_current. A guest import may
     * run elsewhere, so leave the actual free to the owning frame. */
    if (active) retired = active;
    active = NULL;
    rewind_online_room(0); /* Scrub: gameplay rewind is back */
    ready = host = signalled = 0;
    selected = tick = 0;
    retry = probe_until = 0;
    AcquireSRWLockExclusive(&xb_room_lock);
    memset(&xb_remote,0,sizeof xb_remote);
    ReleaseSRWLockExclusive(&xb_room_lock);
}

void xb_disconnect(int hosting)
{
    AcquireSRWLockExclusive(&control);
    if (hosting ? host : selected != 0) close_room();
    ReleaseSRWLockExclusive(&control);
}

static int fallback_key(const u8 *kid)
{
    u64 hash = xb_hash(target.id);
    u8 key[8];
    memcpy(key,&hash,8);
    key[0] = 0x90;
    return target.listed && !memcmp(key,kid,8);
}

static int select_room(u32 ip, const u8 *kid)
{
    XbAdvert ad;
    if (!active && !selected && xb_directory_get(ip,&target,&ad,NULL)) {
        /* A retained browser row can outlive a slot. Accept its fallback
         * key after a real reply, but never dial a replacement room. */
        if (!kid || !memcmp(ad.room.info,kid,8) || fallback_key(kid)) {
            selected = ip;
            xb_tunnel_prepare(ip);
        }
    }
    return selected == ip;
}

int xb_connect_async(u32 ip, const u8 *kid)
{
    AcquireSRWLockExclusive(&control);
    int ok = select_room(ip,kid);
    if (ok && probe_until) {
        ok = kid && !memcmp(kid,probe_kid,8);
        if (ok) probe_until = 0;
    }
    ReleaseSRWLockExclusive(&control);
    return ok;
}

/* Too Human checks the host payload before translating its address.
 * If the direct probe was blocked, let the frame thread punch through
 * and obtain the advert over the normal reconciled channel. Expire the
 * provisional connection if the title rejects the result. */
int xb_qos_remote(u32 ip, const u8 *kid, XbAdvert *ad)
{
    AcquireSRWLockExclusive(&control);
    int start = !selected;
    int state = 0;
    if (select_room(ip,kid)) {
        if (start) {
            memcpy(probe_kid,kid,8);
            probe_until = GetTickCount64()+15000;
        }
        state = -1;
        AcquireSRWLockShared(&xb_room_lock);
        if (ready && xb_remote.listening && xb_remote.size &&
            !memcmp(xb_remote.kid,xb_remote.room.info,8) &&
            (!memcmp(kid,xb_remote.kid,8) || fallback_key(kid))) {
            *ad = xb_remote;
            state = 1;
        }
        ReleaseSRWLockShared(&xb_room_lock);
    }
    ReleaseSRWLockExclusive(&control);
    return state;
}

static void advertise(const XbRoom *room)
{
    char code[NP_LOBBY_CODE], signal[NP_LOBBY_CODE];
    u32 slots[4];
    memcpy(slots,room->slots,sizeof slots);
    /* Too Human seats the host in a reserved slot. Count occupied seats
     * of either kind, but only offer open public seats to the directory. */
    u32 open = _byteswap_ulong(slots[0]), public_used = _byteswap_ulong(slots[2]);
    u32 used = public_used + _byteswap_ulong(slots[3]);
    u32 max = used + open;
    if (max > (u32)game.players) max = (u32)game.players;
    if ((!open && !public_used) || max < 2 || used > max) { np_lobby_leave(); return; }
    if (!used) used = 1;
    if (np_join_code(active,code,sizeof code) == 2)
        np_lobby_announce(game_id,digest,"Player",(int)used,(int)max,code,NULL);
    if (np_lobby_poll_signal(signal,sizeof signal) && np_punch(active,signal))
        port_log("XSession: received lobby signal, punching back\n");
}

static void collect(void)
{
    if (retired) np_close(retired,0);
    retired = NULL;
}

static void advance(void)
{
    XbRoom room;
    static const u8 zero[8] = {0};
    AcquireSRWLockShared(&xb_room_lock);
    room = xb_host.room;
    ReleaseSRWLockShared(&xb_room_lock);
    int publish = memcmp(room.info,zero,8) != 0;
    if (probe_until && GetTickCount64() >= probe_until) close_room();
    if ((host && !publish) || (selected && publish)) close_room();
    collect();
    if (!publish && !selected) {
        xb_directory_tick(game_id,digest);
        return;
    }
    if (!active) {
        if (GetTickCount64() < retry) return;
        NpConfig cfg = config;
        if (publish) {
            unreserve();
            xb_directory_stop();
        } else cfg.join = target.join;
        active = np_start(&game,&cfg);
        if (!active) {
            if (selected) close_room();
            else retry = GetTickCount64()+2000;
            return;
        }
        rewind_online_room(1); /* Scrub: history is read only while the room is up */
        host = publish;
        if (host) {
            np_set_setup(active,NULL,0);
            if (cfg.advertise) xb_probe_start();
            xb_tunnel_set(active);
            ready = 1;
        }
    }
    if (host) advertise(&room);
    else {
        char code[NP_LOBBY_CODE];
        if (!signalled && *target.id && np_join_code(active,code,sizeof code) == 2) {
            np_lobby_send_signal(target.id,code);
            signalled = 1;
        }
        if (!ready) {
            int status = np_join(active,15000);
            if (status == NP_WAIT) return;
            if (status == NP_STOP) { close_room(); return; }
            xb_tunnel_set(active);
            ready = 1;
        }
    }
    np_chan_pump(active,++tick);
    xb_tunnel_tick(tick);
    if (!host) {
        NpTelemetry stats;
        np_telemetry(active,&stats);
        if (!stats.peers) close_room();
    }
}

/* Serialize the sender with channel dispatch (which also updates per-peer
 * acknowledgements). A pending dial leaves early sends in the socket. */
void xb_flush_send(const struct sockaddr_in *addr)
{
    if (addr->sin_addr.s_addr != htonl(INADDR_LOOPBACK)) return;
    AcquireSRWLockShared(&control);
    if (ready) xb_tunnel_flush(addr);
    ReleaseSRWLockShared(&control);
}

void xb_rooms_tick(void)
{
    AcquireSRWLockExclusive(&control);
    advance();
    ReleaseSRWLockExclusive(&control);
}

void xb_rooms_shutdown(void)
{
    AcquireSRWLockExclusive(&control);
    close_room();
    collect();
    unreserve();
    xb_directory_stop();
    ReleaseSRWLockExclusive(&control);
}
