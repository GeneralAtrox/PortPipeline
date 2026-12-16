/* MechAssault's Live directory and LAN discovery share one non-lockstep
 * game channel. The Worker receives only the public listing and signals. */
#include "xbp_ma.h"
#include "np_nat.h"
#include "np_probe.h"
#include "rewind.h"
#include <bcrypt.h>

MaAdvert ma_host;
MaRow ma_rows[NP_MATCH_ROOMS];
int ma_count;
char ma_name[16];
u32 xb_ip;
u8 ma_digest[NET_DIGEST];
static NpConfig cfg;
static NpSession *session;
static NpProbe *probe;
static NpMatchRoom target;
static SOCKET query = INVALID_SOCKET, lan = INVALID_SOCKET;
static SRWLOCK lock = SRWLOCK_INIT;
static MaAdvert published;
static char listing[33];
static int enabled, hosting, connected, searching;
static u32 tick, sequence;
static ULONGLONG next_scan, began;
/* System Link broadcasts on port 1001 before there is a session.
 * Exchange the retail beacon beside the discovery reply. Never put a
 * pre-join packet on the gameplay port. */
typedef struct { u32 ip, seq, size; char buf[448]; } Beacon;
typedef struct { u32 magic, serial; MaAdvert ad; Beacon beacon; } Query;
static Beacon outgoing, incoming;
static u32 delivered[NP_MATCH_ROOMS];
static int announced;
_Static_assert(sizeof(Query)+12 <= NET_MAX_MSG, "probe must fit a datagram");

void ma_broadcast(const char *buf, u32 size)
{
    if (!size || size>sizeof outgoing.buf) return;
    AcquireSRWLockExclusive(&lock);
    outgoing.ip=xb_ip;
    ++outgoing.seq;
    outgoing.size=size;
    memcpy(outgoing.buf,buf,size);
    ReleaseSRWLockExclusive(&lock);
    if (!session) ma_scan();
}
#define MAGIC 0x31414d50u

void ma_addr(u8 *out, u32 ip)
{
    u32 be = htonl(ip);
    memset(out,0,36);
    memcpy(out,&be,4);
    memcpy(out+4,&be,4);
    out[8] = 12;
    out[10] = 2;
    memcpy(out+12,&be,4);
    memcpy(out+16,&be,4);
}

void ma_refresh(void)
{
    AcquireSRWLockExclusive(&lock);
    published = ma_host;
    ReleaseSRWLockExclusive(&lock);
}

static int respond(void *p, int bytes)
{
    Query q;
    if (bytes != sizeof q) return 0;
    memcpy(&q,p,sizeof q);
    if (q.magic != MAGIC) return 0;
    AcquireSRWLockExclusive(&lock);
    q.ad = published;
    if (q.beacon.size && q.beacon.size<=sizeof incoming.buf &&
        (q.beacon.ip!=incoming.ip || q.beacon.seq!=incoming.seq)) {
        incoming=q.beacon;
        announced=1;
    }
    q.beacon=outgoing;
    ReleaseSRWLockExclusive(&lock);
    memcpy(p,&q,sizeof q);
    return sizeof q;
}

static int pack(void *ctx, u8 bucket, int full, void *out, u32 cap)
{
    (void)ctx; (void)bucket; (void)full;
    if (cap < sizeof published) return -1;
    memcpy(out,&published,sizeof published);
    return sizeof published;
}

static void unpack(void *ctx, u8 bucket, const void *data, u32 size)
{
    (void)ctx; (void)bucket;
    if (size == sizeof published) memcpy(&published,data,size);
}

static SOCKET socket_at(u16 port)
{
    SOCKET s = socket(AF_INET,SOCK_DGRAM,0);
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    u_long nonblock = 1;
    if (s != INVALID_SOCKET && (bind(s,(struct sockaddr *)&a,sizeof a) || ioctlsocket(s,FIONBIO,&nonblock))) {
        closesocket(s);
        return INVALID_SOCKET;
    }
    return s;
}

static void ask(NpAddress a, const void *data, int n)
{
    if (!a.ip || !a.port || query == INVALID_SOCKET) return;
    struct sockaddr_in to = {0};
    to.sin_family = AF_INET;
    to.sin_port = a.port;
    to.sin_addr.s_addr = a.ip;
    sendto(query,data,n,0,(struct sockaddr *)&to,sizeof to);
}

static void browse(void)
{
    static NpMatchRoom list[NP_MATCH_ROOMS];
    static MaRow saved[NP_MATCH_ROOMS];
    int ms[NP_MATCH_ROOMS] = {0};
    if (query == INVALID_SOCKET) query = socket_at(0);
    if (!probe) probe = np_probe_open();
    if (GetTickCount64() >= next_scan) {
        next_scan = GetTickCount64()+750;
        int n = np_match_rooms(MA_GAME,ma_digest,MA_PORT,NULL,NULL,list,NP_MATCH_ROOMS);
        memcpy(saved,ma_rows,sizeof saved);
        int old = ma_count;
        ma_count = 0;
        for (int i = 0; i < n; i++) {
            if (list[i].max && list[i].used >= list[i].max) continue;
            if (!list[i].listed && ma_count && np_probe_local(list[i].lan)) continue;
            MaRow *r = &ma_rows[ma_count];
            memset(r,0,sizeof *r);
            for (int j = 0; j < old; j++)
                if (!strcmp(saved[j].match.join,list[i].join)) *r = saved[j];
            /* A repeated directory poll must not erase richer probe data. */
            int changed = !r->valid || strcmp(r->match.name,list[i].name) ||
                r->match.used!=list[i].used || r->match.max!=list[i].max;
            r->match = list[i];
            if (!r->serial) r->serial = ++sequence;
            Query q = {MAGIC,r->serial,{0},{0}};
            q.beacon=outgoing;
            NpCode code;
            if (np_code_decode(r->match.join,&code)) {
                if (changed && ma_directory_ad(r,code.nonce)) r->valid = 1;
                u8 packet[12+sizeof q] = {'P','G','2',2};
                memcpy(packet+4,&code.nonce,8);
                memcpy(packet+12,&q,sizeof q);
                ask(code.lan,packet,sizeof packet);
                ask(code.wan,packet,sizeof packet);
            } else {
                char ip[32];
                memcpy(ip,r->match.lan,sizeof ip);
                char *colon = strchr(ip,':');
                NpAddress to = {0};
                if (colon) *colon = 0;
                to.port = htons(MA_PORT+2);
                if (inet_pton(AF_INET,ip,&to.ip)==1) ask(to,&q,sizeof q);
            }
            if (probe) np_probe_send(probe,ma_count,r->match.join);
            ++ma_count;
        }
    }
    if (probe) np_probe_poll(probe,ms,ma_count);
    for (int i = 0; i < ma_count; i++) if (ms[i] > 0) ma_rows[i].ms = ms[i];
    for (int k = 0; k < 64 && query != INVALID_SOCKET; k++) {
        u8 packet[12+sizeof(Query)];
        int n = recv(query,(char *)packet,sizeof packet,0);
        if (n < 0) break;
        Query q;
        int pg = n == sizeof packet && !memcmp(packet,"PG2\3",4);
        if (n != sizeof q && !pg) continue;
        memcpy(&q,packet+(pg ? 12 : 0),sizeof q);
        if (q.magic != MAGIC || q.ad.count > 32 || q.ad.qos_size > 64 || q.ad.max > 8) continue;
        for (int i = 0; i < ma_count; i++) {
            MaRow *r = ma_rows+i;
            if (r->serial != q.serial) continue;
            NpCode code;
            if (pg && (!np_code_decode(r->match.join,&code) || memcmp(packet+4,&code.nonce,8))) continue;
            if (q.beacon.size && q.beacon.size<=sizeof q.beacon.buf &&
                delivered[i]!=(q.beacon.seq^q.beacon.ip)) {
                ma_link_receive(q.beacon.buf,q.beacon.size,q.beacon.ip);
                delivered[i]=q.beacon.seq^q.beacon.ip;
            }
            /* A late probe must not invalidate a handle already returned
             * by XOnlineMatchSearch. */
            if (r->valid && r->match.listed) memcpy(q.ad.kid,r->ad.kid,8);
            r->ad = q.ad;
            r->valid = 1;
        }
    }
}

void ma_scan(void)
{
    if (session) return;
    if (!searching) began = GetTickCount64(), next_scan = 0;
    searching = 1;
    browse();
}
int ma_scanned(void)
{
    for (int i = 0; i < ma_count; i++) if (ma_rows[i].valid) return 1;
    return GetTickCount64()-began > (np_match_lobby_answered() ? 1600u : 5000u);
}
int ma_active(void) { return session != NULL; }

int ma_init(void)
{
    WSADATA ws;
    if (WSAStartup(MAKEWORD(2,2),&ws)) return 0;
    cfg.port = MA_PORT;
    cfg.advertise = cfg.internet = 1;
    cfg.pred_max = -1;
    cfg.probe_reply = respond;
    BCryptHash(BCRYPT_SHA256_ALG_HANDLE,NULL,0,(PUCHAR)MA_SHA,64,cfg.digest,NET_DIGEST);
    memcpy(cfg.code_digest,"MA/XOnline/v2",13);
    np_match_digest(&cfg,0,ma_digest);
    np_match_name("MA1",ma_name,sizeof ma_name);
    xb_ip = 0x0a000000u | (GetCurrentProcessId() & 0xffffffu);
    np_lobby_use_default();
    enabled = 1;
    return 1;
}

void ma_leave(void)
{
    xb_tunnel_set(NULL);
    if (session) np_leave(session,150), np_close(session,0);
    session = NULL;
    rewind_online_room(0);
    if (hosting) np_match_unlist(), np_lobby_flush(500);
    if (lan != INVALID_SOCKET) closesocket(lan);
    lan = INVALID_SOCKET;
    np_match_close();
    np_probe_close(probe);
    probe = NULL;
    if (query != INVALID_SOCKET) closesocket(query);
    query = INVALID_SOCKET;
    ma_link_close();
    memset(&incoming,0,sizeof incoming);
    memset(&outgoing,0,sizeof outgoing);
    memset(delivered,0,sizeof delivered);
    announced=0;
    tick = 0;
    ma_count = searching = hosting = connected = 0;
}

static int open_room(int host)
{
    static const PortAddonNetOps ops = { .bucket_count=1, .reconcile_every=30,
        .bucket_pack=pack, .bucket_unpack=unpack, .client_apply=xb_tunnel_receive };
    NpGame game = { .players=8, .input_size=1, .addon=&ops };
    if (np_current()) return 0;
    np_match_close();
    searching = 0;
    cfg.join = host ? NULL : target.join;
    session = np_start(&game,&cfg);
    if (!session) return 0;
    rewind_online_room(1); /* Scrub: history is read only while the room is up */
    hosting = host;
    if (host) {
        lan = socket_at(MA_PORT+2);
        np_set_setup(session,NULL,0);
        xb_tunnel_set(session);
        connected = 1;
    } else xb_tunnel_prepare(XB_HOST_IP);
    return 1;
}

int ma_publish(void)
{
    ma_listing(listing);
    ma_refresh();
    return hosting || (!session && open_room(1));
}

int ma_select(u32 ip, const u8 *kid)
{
    if (session) return 1;
    for (int i = 0; i < ma_count; i++) {
        MaRow *r = ma_rows+i;
        if (!r->valid) continue;
        if (kid ? memcmp(r->ad.kid,kid,8)!=0 : ip != XB_HOST_IP+(u32)i) continue;
        target = r->match;
        return open_room(0);
    }
    return 0;
}

void ma_poll(void)
{
    if (!enabled) return;
    if (searching) browse();
    if (!session) return;
    char code[96], signal[96];
    int reach = np_join_code(session,code,sizeof code);
    if (np_end(session)) { ma_leave(); return; }
    if (hosting) {
        AcquireSRWLockExclusive(&lock);
        if (announced) {
            ma_link_receive(incoming.buf,incoming.size,incoming.ip);
            announced=0;
        }
        ReleaseSRWLockExclusive(&lock);
        u32 used = np_room_players(session);
        if (used < ma_host.used) used = ma_host.used;
        if (np_match_host(MA_GAME,ma_digest,listing,(int)used,(int)ma_host.max,code,reach,signal,sizeof signal))
            np_punch(session,signal);
        for (int k = 0; k < 32 && lan != INVALID_SOCKET; k++) {
            struct sockaddr_in from;
            int len = sizeof from;
            Query q;
            int n = recvfrom(lan,(char *)&q,sizeof q,0,(struct sockaddr *)&from,&len);
            if (n < 0) break;
            if (respond(&q,n)) sendto(lan,(char *)&q,n,0,(struct sockaddr *)&from,len);
        }
    } else if (!connected) {
        if (reach == 2) np_match_guest(target.id,code);
        int status = np_join(session,30000);
        if (status == NP_WAIT) return;
        if (status == NP_STOP) { ma_leave(); return; }
        xb_tunnel_set(session);
        connected = 1;
    }
    np_chan_pump(session,++tick);
    xb_tunnel_tick(tick);
}

void ma_stop(void)
{
    if (!enabled) return;
    ma_leave();
    ma_sockets_close();
    ma_live_reset();
    WSACleanup();
    enabled = 0;
}
