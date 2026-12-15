/* Directory slots stay stable across lobby reordering. Only the frame
 * thread drives discovery. Import threads take short, read-only snapshots. */
#include "xb_net_internal.h"
#include "np_nat.h"
#include "np_probe.h"

typedef struct { u32 magic, title, nonce, kind; u8 kid[8]; } Query;
typedef struct {
    NpMatchRoom match;
    XbAdvert ad;
    ULONGLONG sent;
    u32 sequence;
    int visible, real, have;
    u8 incoming[XB_QOS_MAX], kid[8];
    u16 size;
} RemoteDirectoryEntry;

static RemoteDirectoryEntry dir[32];
static SRWLOCK guard = SRWLOCK_INIT;
static SOCKET client = INVALID_SOCKET;
static NpProbe *probe;
static int times[32];
static ULONGLONG refresh;
static u32 serial;
enum { MAGIC = 0x32584250, PREFIX = 12, PART = 1024 };

/* Send both halves in parallel, below MTU. The padded request bounds
 * response size even for a full 1024-byte QoS payload. */
int xb_advert_reply(void *packet, int len)
{
    Query q;
    if (len != sizeof q+PART) return 0;
    memcpy(&q,packet,sizeof q);
    if (q.magic != MAGIC || q.title != xb_title || q.kind < 3 || q.kind > 4) return 0;
    AcquireSRWLockShared(&xb_room_lock);
    int bytes = 0;
    static const u8 zero[8] = {0};
    if (memcmp(xb_host.room.info,zero,8) && (q.kind == 3 ||
        (xb_host.listening && xb_host.size && !memcmp(xb_host.room.info,xb_host.kid,8)))) {
        memcpy(q.kid,xb_host.room.info,8);
        memcpy(packet,&q,sizeof q);
        size_t at = q.kind == 3 ? 0 : offsetof(XbAdvert,qos);
        size_t n = q.kind == 3 ? offsetof(XbAdvert,qos) : sizeof xb_host.qos;
        u8 *data = (u8 *)packet+sizeof q;
        memcpy(data,(const u8 *)&xb_host+at,n);
        if (q.kind == 3) {
            memcpy(data+n,&xb_host.size,2);
            data[n+2] = xb_host.listening;
            n += 3;
        }
        bytes = (int)(sizeof q+n);
    }
    ReleaseSRWLockShared(&xb_room_lock);
    return bytes;
}

static void endpoint(NpAddress to, const void *packet, int bytes)
{
    if (!to.ip || !to.port) return;
    struct sockaddr_in dest = {0};
    dest.sin_family = AF_INET;
    dest.sin_addr.s_addr = to.ip;
    dest.sin_port = to.port;
    sendto(client,packet,bytes,0,(struct sockaddr *)&dest,sizeof dest);
}

static void ask(RemoteDirectoryEntry *e)
{
    Query q = {MAGIC,xb_title,e->sequence,1,{0}};
    NpCode code;
    if (np_code_decode(e->match.join,&code)) {
        u8 packet[PREFIX+sizeof q+PART] = {'P','G','2',2};
        memcpy(packet+4,&code.nonce,8);
        for (q.kind = 3; q.kind <= 4; ++q.kind) {
            memcpy(packet+PREFIX,&q,sizeof q);
            endpoint(code.lan,packet,sizeof packet);
            endpoint(code.wan,packet,sizeof packet);
        }
    } else {
        char ip[32];
        snprintf(ip,sizeof ip,"%s",e->match.lan);
        char *port = strchr(ip,':');
        if (!port) return;
        *port = 0;
        NpAddress to = {0};
        to.port = htons(XB_NP_PORT+2);
        if (inet_pton(AF_INET,ip,&to.ip) == 1) endpoint(to,&q,sizeof q);
    }
}

static void receive(void)
{
    for (int k = 0; k < 128; ++k) {
        u8 packet[PREFIX+sizeof(Query)+PART];
        struct sockaddr_in from;
        int len = sizeof from;
        int bytes = recvfrom(client,(char *)packet,sizeof packet,0,(struct sockaddr *)&from,&len);
        if (bytes < 0) break;
        int pg = bytes >= PREFIX && !memcmp(packet,"PG2\x03",4);
        int offset = pg ? PREFIX : 0;
        Query q;
        if (bytes < offset+(int)sizeof q) continue;
        memcpy(&q,packet+offset,sizeof q);
        if (q.magic != MAGIC || q.title != xb_title) continue;
        RemoteDirectoryEntry *e = dir+(q.nonce%32);
        if (!e->visible || e->sequence != q.nonce || pg != e->match.listed) continue;
        if (pg) {
            NpCode code;
            if (!np_code_decode(e->match.join,&code) || memcmp(&code.nonce,packet+4,8)) continue;
        } else {
            char ip[32];
            if (!inet_ntop(AF_INET,&from.sin_addr,ip,sizeof ip) ||
                strncmp(ip,e->match.lan,strlen(ip)) || e->match.lan[strlen(ip)] != ':' ||
                from.sin_port != htons(XB_NP_PORT+2)) continue;
        }
        u8 *data = packet+offset+sizeof q;
        int n = bytes-offset-(int)sizeof q;
        XbAdvert *a = &e->ad;
        /* The original +2 RoomReply includes DWORD tail padding. */
        if ((!pg && q.kind == 1 && (n == sizeof(XbRoom) || n == ((sizeof(XbRoom)+3)&~3u))) ||
            (pg && q.kind == 3 && n == offsetof(XbAdvert,qos)+3)) {
            XbRoom room;
            memcpy(&room,data,sizeof room);
            if (room.nctx > 16 || room.nprop > 16) continue;
            if (pg) {
                u16 size;
                memcpy(&size,data+offsetof(XbAdvert,qos),2);
                if (size > XB_QOS_MAX || memcmp(room.info,q.kid,8)) continue;
                memcpy(a->kid,data+sizeof room,8);
                a->listening = data[n-1];
                e->size = size;
                a->size = 0;
                if (e->have && !memcmp(e->kid,q.kid,8)) {
                    memcpy(a->qos,e->incoming,size);
                    a->size = size;
                }
            } else {
                q.kind = 2;
                memcpy(q.kid,room.info,8);
                sendto(client,(char *)&q,sizeof q,0,(struct sockaddr *)&from,len);
            }
            a->room = room;
            e->real = 1;
        } else if (((pg && q.kind == 4) || (!pg && q.kind == 2)) && n <= XB_QOS_MAX) {
            if (pg && n == XB_QOS_MAX) {
                memcpy(e->incoming,data,XB_QOS_MAX);
                memcpy(e->kid,q.kid,8);
                e->have = 1;
                if (!memcmp(q.kid,a->room.info,8)) {
                    memcpy(a->qos,data,e->size);
                    a->size = e->size;
                }
            } else if (!pg && !memcmp(a->room.info,q.kid,8)) {
                memcpy(a->qos,data,(size_t)n);
                memcpy(a->kid,q.kid,8);
                a->listening = 1;
                a->size = (u16)n;
            }
        }
    }
}

static void fallback(RemoteDirectoryEntry *e)
{
    XbRoom *r = &e->ad.room;
    u64 hash = xb_hash(e->match.id);
    memcpy(r->info,&hash,8);
    r->info[0] = 0x90;
    memcpy(r->info+44,&hash,8);
    memcpy(r->info+52,&hash,8);
    memcpy(r->owner,&hash,8);
    memcpy(r->info+24,&hash,8);
    r->info[16] = 12;
    r->info[17] = 2;
    int max = e->match.max > 0 ? e->match.max : 0;
    int used = e->match.used < 0 ? 0 : e->match.used > max ? max : e->match.used;
    u32 slots[4] = {_byteswap_ulong((u32)(max-used)),0,_byteswap_ulong((u32)used),0};
    memcpy(r->slots,slots,sizeof slots);
}

void xb_directory_tick(const char *game, const u8 *digest)
{
    ULONGLONG now = GetTickCount64();
    NpMatchRoom rooms[32];
    int count = -1;
    if (now >= refresh) {
        if (!probe) probe = np_probe_open();
        if (client == INVALID_SOCKET) {
            client = socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);
            u_long nonblocking = 1;
            if (client != INVALID_SOCKET && ioctlsocket(client,FIONBIO,&nonblocking)) {
                closesocket(client);
                client = INVALID_SOCKET;
            }
        }
        count = np_match_rooms(game,digest,XB_NP_PORT,NULL,NULL,rooms,32);
        refresh = now+200;
    }
    AcquireSRWLockExclusive(&guard);
    np_probe_poll(probe,times,32);
    if (client != INVALID_SOCKET) receive();
    if (count >= 0) {
        for (int j = 0; j < 32; ++j) dir[j].visible = 0;
        /* Retain existing entries before allocating new slots. */
        for (int pass = 0; pass < 2; ++pass) for (int i = 0; i < count; ++i) {
            NpMatchRoom *m = rooms+i;
            int j = 0;
            while (j < 32 && strcmp(dir[j].match.join,m->join)) ++j;
            if (j == 32) {
                if (!pass) continue;
                for (j = 0; j < 32 && dir[j].visible; ++j) {}
                if (j == 32) continue;
                memset(dir+j,0,sizeof dir[j]);
                times[j] = 0;
            } else if (pass) continue;
            RemoteDirectoryEntry *e = dir+j;
            e->visible = 1;
            e->match = *m;
            if (!e->real && m->listed) fallback(e);
            if (!e->sent || now-e->sent >= 3000) {
                e->sent = now;
                e->have = 0;
                e->sequence = (++serial<<5)+(u32)j;
                np_probe_send(probe,j,m->join);
                if (client != INVALID_SOCKET) ask(e);
            }
        }
    }
    ReleaseSRWLockExclusive(&guard);
}

int xb_directory_get(u32 ip, NpMatchRoom *room, XbAdvert *ad, int *ms)
{
    unsigned i = ip-XB_DIR_IP;
    if (i >= 32) return 0;
    AcquireSRWLockShared(&guard);
    int found = dir[i].visible;
    if (found) {
        if (room) *room = dir[i].match;
        if (ad) *ad = dir[i].ad;
        if (ms) *ms = times[i];
    }
    ReleaseSRWLockShared(&guard);
    return found;
}

int xb_find_rooms(XbRoom *rooms, int capacity, u32 *synthetic)
{
    int n = 0;
    *synthetic = 0;
    AcquireSRWLockShared(&guard);
    for (int i = 0; i < 32 && n < capacity; ++i) {
        RemoteDirectoryEntry *e = dir+i;
        if (!e->visible || (!e->real && !e->match.listed)) continue;
        /* Different local adapters can advertise the same host. Prefer
         * its lobby code so the join still exchanges return signals. */
        if (!e->match.listed) {
            int j = 0;
            while (j < 32 && !(dir[j].visible && dir[j].match.listed &&
                   !memcmp(dir[j].ad.room.info,e->ad.room.info,8))) ++j;
            if (j < 32) continue;
        }
        if (!e->real) *synthetic |= 1u << n;
        XbRoom *r = rooms+n++;
        *r = e->ad.room;
        u32 ip = _byteswap_ulong(XB_DIR_IP+i);
        memcpy(r->info+8,&ip,4);
        memcpy(r->info+12,&ip,4);
    }
    ReleaseSRWLockShared(&guard);
    return n;
}

void xb_directory_stop(void)
{
    np_match_close();
    np_probe_close(probe);
    probe = NULL;
    if (client != INVALID_SOCKET) closesocket(client);
    client = INVALID_SOCKET;
    AcquireSRWLockExclusive(&guard);
    memset(dir,0,sizeof dir);
    refresh = 0;
    ReleaseSRWLockExclusive(&guard);
}
