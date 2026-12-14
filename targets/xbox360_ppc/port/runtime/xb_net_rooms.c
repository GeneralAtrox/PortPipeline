/* The base owns overlay rooms. A title creating a peer session directly
 * also gets an advertised LAN room. Only the frame thread pumps v2. */
#include "xb_net_internal.h"

static NpSession *automatic, *active;
static NpGame game;
static NpConfig config;
static u32 tick;
static ULONGLONG retry;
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
    static const u8 zero[8] = {0};
    xb_invite(memcmp(ad.room.info,zero,8) ? &ad.room : NULL);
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

void xb_rooms_init(void)
{
    game.players = NP_MAX_PLAYERS;
    game.input_size = 1;
    game.addon = &ops;
    game.log = log_line;
    config.port = XB_NP_PORT;
    config.advertise = 1;
    config.pred_max = -1;
    memcpy(config.digest,&xb_title,4);
    np_live_register(&game,&config);
}

void xb_rooms_tick(void)
{
    NpSession *ui = NULL;
    if (InterlockedExchange(&xb_request_ui,0)) np_ui_request(1);
    int status = np_live_poll(&ui,NULL);
    AcquireSRWLockShared(&xb_room_lock);
    static const u8 zero[8] = {0};
    int publish = memcmp(xb_host.room.info,zero,8) != 0;
    ReleaseSRWLockShared(&xb_room_lock);
    if (automatic && (!publish || ui || status == NP_WAIT)) {
        np_close(automatic,0);
        automatic = NULL;
    }
    if (publish && !ui && !automatic && status != NP_WAIT && GetTickCount64() >= retry) {
        automatic = np_start(&game,&config);
        if (automatic) {
            np_set_setup(automatic,NULL,0);
            port_log("XSession: advertising LAN room on %d\n",config.port);
        }
        retry = GetTickCount64()+2000;
    }
    NpSession *current = ui ? ui : automatic;
    if (current != active) {
        active = current;
        xb_tunnel_set(current);
        xb_invite(NULL);
        host = current && np_is_host(current);
        tick = 0;
        AcquireSRWLockExclusive(&xb_room_lock);
        memset(&xb_remote,0,sizeof xb_remote);
        ReleaseSRWLockExclusive(&xb_room_lock);
        if (current) port_log("XSession: v2 %s, seat %d\n",host ? "host" : "guest",np_slot(current));
    }
    if (publish && !(tick % 60)) xb_probe_start();
    if (current) {
        np_chan_pump(current,++tick);
        xb_tunnel_tick(tick);
    }
}

void xb_rooms_shutdown(void)
{
    xb_tunnel_set(NULL);
    if (automatic) np_close(automatic,0);
    automatic = active = NULL;
    np_live_register(NULL,NULL);
}
