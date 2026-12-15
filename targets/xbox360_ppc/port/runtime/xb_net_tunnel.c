/* v2 transports room traffic, including when peers cannot route to one
 * another's LAN IPs. Loopback endpoints keep native Winsock readiness and
 * overlapped semantics. Outbound sends are serialized by lock.
 * Port fields are network order. A route names a guest socket, never an
 * arbitrary host service. */
#include "xb_net_internal.h"

enum { HELLO = 0x3600, DATAGRAM, OPEN_STREAM, STREAM, FINISH };
enum { ALL = 255, PAYLOAD = 1350, UDP_MAX = 65507 };
typedef struct sockaddr_in Addr;
typedef struct {
    u8 from, to;
    u16 source, dest;
    u16 offset, total;
    u32 ip;
    u8 bytes[PAYLOAD];
} Packet;
#define HEADER ((u32)offsetof(Packet,bytes))

typedef struct {
    SOCKET s;
    u8 seat;
    u16 peer_port, local_port;
    Addr endpoint;
    int type, listener, connecting, closing;
    u32 queued;
    u8 buffer[256*1024];
} Route;

static SRWLOCK lock = SRWLOCK_INIT;
static Route routes[96];
static NpSession *room;
static u32 addresses[NP_MAX_PLAYERS];
static ULONGLONG seen[NP_MAX_PLAYERS];
/* Events from one seat are delivered in order. Reassemble at most one
 * datagram per sender and never allocate from a remote length. */
static struct {
    u16 source, dest, total, have;
    u8 bytes[UDP_MAX];
} fragments[NP_MAX_PLAYERS];
static u8 self;
static int is_host;
static u32 pending;
static u32 frame;

static void drop(Route *r)
{
    if (r->s) closesocket(r->s);
    memset(r,0,sizeof *r);
}

void xb_tunnel_prepare(u32 ip)
{
    AcquireSRWLockExclusive(&lock);
    pending = ip;
    ReleaseSRWLockExclusive(&lock);
}

void xb_tunnel_set(NpSession *session)
{
    AcquireSRWLockExclusive(&lock);
    /* While joining, Winsock holds initial datagrams and stream opens
     * on the loopback endpoints. Preserve them until the seat is known. */
    if (!session || !pending)
        for (unsigned i = 0; i < XB_COUNT(routes); ++i)
            if (routes[i].s) drop(routes+i);
    memset(addresses,0,sizeof addresses);
    memset(fragments,0,sizeof fragments);
    room = session;
    if (room) {
        is_host = np_is_host(room);
        self = (u8)np_slot(room);
        addresses[0] = pending;
        seen[0] = GetTickCount64();
    }
    pending = 0;
    ReleaseSRWLockExclusive(&lock);
}

static u32 address(unsigned seat)
{
    if (seat == ALL) return INADDR_BROADCAST;
    if (!is_host && !seat) return XB_HOST_IP;
    u32 ip = addresses[seat];
    if (ip && ip != xb_ip) {
        for (unsigned i = 0; i < NP_MAX_PLAYERS; ++i)
            if (i != seat && ip == addresses[i]) return 0x7ff40001u+seat;
        return ip;
    }
    return 0x7ff40001u+seat;
}

/* A directory join gives the host a stable virtual address. Full Auto
 * translates the host's own XNADDR again after the handshake, then
 * compares it with recvfrom's source on every race update. */
u32 xb_tunnel_ip(u32 ip)
{
    AcquireSRWLockShared(&lock);
    if (room && !is_host && ip != xb_ip && ip == addresses[0]) ip = XB_HOST_IP;
    ReleaseSRWLockShared(&lock);
    return ip;
}

static Route *find_route(u8 seat, u16 peer_port, int type, u16 local_port)
{
    for (unsigned i = 0; i < XB_COUNT(routes); ++i) {
        Route *r = routes+i;
        if (r->s && r->seat == seat && r->peer_port == peer_port && r->type == type &&
            (type == SOCK_DGRAM || (local_port ? r->local_port == local_port : r->listener))) return r;
    }
    return NULL;
}

static Route *new_route(u8 seat, u16 port, int type, int listener)
{
    for (unsigned i = 0; i < XB_COUNT(routes); ++i) {
        Route *r = routes+i;
        if (r->s) continue;
        SOCKET s = socket(AF_INET,type,0);
        if (s == INVALID_SOCKET) return NULL;
        Addr a = {0};
        int size = sizeof a;
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        u_long nonblocking = 1;
        if (bind(s,(struct sockaddr *)&a,size) || getsockname(s,(struct sockaddr *)&a,&size) ||
            ioctlsocket(s,FIONBIO,&nonblocking) || (listener && listen(s,4))) {
            closesocket(s);
            return NULL;
        }
        r->s = s;
        r->endpoint = a;
        r->seat = seat;
        r->peer_port = port;
        r->type = type;
        r->listener = listener;
        return r;
    }
    return NULL;
}

int xb_route(SOCKET s, Addr *addr)
{
    int ok = 1;
    u32 ip = ntohl(addr->sin_addr.s_addr);
    AcquireSRWLockExclusive(&lock);
    if ((room || pending) && (ip != INADDR_LOOPBACK || xb_ip == INADDR_LOOPBACK)) {
        int seat = (pending || !is_host) && ip == XB_HOST_IP ? 0 : -1;
        for (int i = 0; i < NP_MAX_PLAYERS; ++i) {
            if (i == self || !addresses[i]) continue;
            if (ip == INADDR_BROADCAST) seat = ALL;
            else if (ip == address(i) || ip == addresses[i]) { seat = i; break; }
        }
        if (!is_host && seat < 0) {
            AcquireSRWLockShared(&xb_room_lock);
            u32 host_ip;
            memcpy(&host_ip,xb_remote.room.info+8,4);
            ReleaseSRWLockShared(&xb_room_lock);
            if (host_ip && addr->sin_addr.s_addr == host_ip) seat = 0;
        }
        if (seat >= 0) {
            int type, n = sizeof type;
            ok = 0;
            if (!getsockopt(s,SOL_SOCKET,SO_TYPE,(char *)&type,&n)) {
                Route *r = find_route((u8)seat,addr->sin_port,type,0);
                if (!r) r = new_route((u8)seat,addr->sin_port,type,type == SOCK_STREAM);
                if (r) *addr = r->endpoint, ok = 1;
            }
        }
    }
    ReleaseSRWLockExclusive(&lock);
    return ok;
}

void xb_unroute(Addr *addr)
{
    if (addr->sin_addr.s_addr != htonl(INADDR_LOOPBACK)) return;
    AcquireSRWLockShared(&lock);
    for (unsigned i = 0; i < XB_COUNT(routes); ++i) {
        Route *r = routes+i;
        if (r->s && r->endpoint.sin_port == addr->sin_port) {
            addr->sin_addr.s_addr = htonl(address(r->seat));
            addr->sin_port = r->peer_port;
            break;
        }
    }
    ReleaseSRWLockShared(&lock);
}

static int transmit(Route *r, u16 kind, u16 source, Packet *packet, u32 n)
{
    packet->from = self;
    packet->to = r ? r->seat : ALL;
    packet->source = source;
    packet->dest = r ? r->peer_port : 0;
    packet->ip = xb_ip;
    return np_chan_send_event(room,frame,kind,packet,HEADER+n);
}

static void incoming(const Packet *p, u16 kind, u32 len)
{
    Addr local;
    int type = kind == DATAGRAM ? SOCK_DGRAM : SOCK_STREAM;
    Route *r = find_route(p->from,p->source,type,p->dest);
    if (kind == DATAGRAM) {
        unsigned i = p->from;
        if (p->total > UDP_MAX || p->offset+len > p->total) return;
        if (!p->offset) {
            fragments[i].source = p->source;
            fragments[i].dest = p->dest;
            fragments[i].total = p->total;
            fragments[i].have = 0;
        }
        if (fragments[i].have != p->offset || fragments[i].source != p->source ||
            fragments[i].dest != p->dest || fragments[i].total != p->total) return;
        memcpy(fragments[i].bytes+p->offset,p->bytes,len);
        fragments[i].have += (u16)len;
        if (fragments[i].have != p->total) return;
        fragments[i].have = 0;
        if (!xb_local_endpoint(p->dest,type,&local)) return;
        if (!r) r = new_route(p->from,p->source,type,0);
        if (r) sendto(r->s,(const char *)fragments[i].bytes,p->total,0,(struct sockaddr *)&local,sizeof local);
    } else if (kind == OPEN_STREAM) {
        if (r || !xb_local_endpoint(p->dest,type,&local)) return;
        r = new_route(p->from,p->source,type,0);
        if (!r) return;
        r->local_port = p->dest;
        if (connect(r->s,(struct sockaddr *)&local,sizeof local)) {
            if (WSAGetLastError() != WSAEWOULDBLOCK) drop(r);
            else r->connecting = 1;
        }
    } else if (r && !r->listener) {
        if (kind == FINISH) { r->closing = 1; return; }
        if (len > sizeof r->buffer-r->queued) { drop(r); return; }
        memcpy(r->buffer+r->queued,p->bytes,len);
        r->queued += len;
    }
}

void xb_tunnel_receive(void *ctx, u32 tick, u8 channel, u16 kind, const void *data, u32 size)
{
    (void)ctx; (void)tick;
    Packet packet;
    if (channel != NP_CHAN_EVENT || kind < HELLO || kind > FINISH ||
        size < HEADER || size > HEADER+PAYLOAD) return;
    memcpy(&packet,data,size);
    if (packet.from >= NP_MAX_PLAYERS || packet.from == self ||
        (packet.to >= NP_MAX_PLAYERS && packet.to != ALL)) return;
    if (is_host && packet.from != np_chan_stamp(room)->seat) return;
    AcquireSRWLockExclusive(&lock);
    addresses[packet.from] = packet.ip;
    seen[packet.from] = GetTickCount64();
    if (is_host && packet.to != self) np_chan_send_event(room,frame,kind,&packet,size);
    if (kind != HELLO && packet.source && packet.dest && (packet.to == self || packet.to == ALL))
        incoming(&packet,kind,size-HEADER);
    ReleaseSRWLockExclusive(&lock);
}

static void pump(Route *r)
{
    Packet packet = {0};
    Addr local;
    int len = sizeof local;
    if (r->type == SOCK_DGRAM) {
        static u8 bytes[UDP_MAX]; /* protected by lock */
        for (int j = 0; j < 32; ++j) {
            int n = recvfrom(r->s,(char *)bytes,UDP_MAX,0,(struct sockaddr *)&local,&len);
            if (n < 0) break;
            packet.total = (u16)n;
            int pos = 0;
            do {
                int chunk = n-pos > PAYLOAD ? PAYLOAD : n-pos;
                packet.offset = (u16)pos;
                memcpy(packet.bytes,bytes+pos,(size_t)chunk);
                if (!transmit(r,DATAGRAM,local.sin_port,&packet,(u32)chunk)) break;
                pos += chunk;
            } while (pos < n);
        }
        return;
    }
    if (r->listener) {
        SOCKET connection = accept(r->s,(struct sockaddr *)&local,&len);
        if (connection == INVALID_SOCKET) return;
        closesocket(r->s);
        r->s = connection;
        r->listener = 0;
        r->local_port = local.sin_port;
        if (!transmit(r,OPEN_STREAM,r->local_port,&packet,0)) drop(r);
        return;
    }
    if (r->connecting) {
        WSAPOLLFD f = {r->s,POLLWRNORM,0};
        if (WSAPoll(&f,1,0) <= 0) return;
        r->connecting = 0;
    }
    if (r->queued) {
        int n = send(r->s,(char *)r->buffer,(int)r->queued,0);
        if (n > 0) {
            r->queued -= n;
            memmove(r->buffer,r->buffer+n,r->queued);
        } else if (WSAGetLastError() != WSAEWOULDBLOCK) { drop(r); return; }
    }
    if (r->closing) {
        if (!r->queued) drop(r);
        return;
    }
    for (int j = 0; j < 8; ++j) {
        int n = recv(r->s,(char *)packet.bytes,PAYLOAD,0);
        if (n < 0 && WSAGetLastError() == WSAEWOULDBLOCK) return;
        if (n <= 0 || !transmit(r,STREAM,r->local_port,&packet,(u32)n)) {
            transmit(r,FINISH,r->local_port,&packet,0);
            drop(r);
            return;
        }
    }
}

/* The channel publishes immediately to the transport and wakes its UDP
 * worker. Drain only the addressed loopback route, never advance a frame
 * or run game callbacks on the sender thread. */
void xb_tunnel_flush(const Addr *addr)
{
    AcquireSRWLockExclusive(&lock);
    for (unsigned i = 0; room && i < XB_COUNT(routes); ++i) {
        Route *r = routes+i;
        if (r->s && r->type == SOCK_DGRAM && r->endpoint.sin_port == addr->sin_port) {
            pump(r);
            break;
        }
    }
    ReleaseSRWLockExclusive(&lock);
}

void xb_tunnel_tick(u32 tick)
{
    AcquireSRWLockExclusive(&lock);
    frame = tick;
    if (tick%30 == 1) {
        Packet hello = {0};
        transmit(NULL,HELLO,0,&hello,0);
        ULONGLONG now = GetTickCount64();
        for (unsigned i = 0; i < NP_MAX_PLAYERS; ++i) {
            if (!addresses[i] || now-seen[i] < 15000) continue;
            addresses[i] = 0;
            for (unsigned j = 0; j < XB_COUNT(routes); ++j)
                if (routes[j].seat == i) drop(routes+j);
        }
    }
    for (unsigned i = 0; i < XB_COUNT(routes); ++i)
        if (routes[i].s) pump(routes+i);
    ReleaseSRWLockExclusive(&lock);
}
