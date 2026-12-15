/* XDK stdcall exports above CXnSock. Guest handles and ports are virtual.
 * Bind only ephemeral loopback sockets. Only np_chan leaves this machine. */
#include "xbp_ma.h"
typedef struct sockaddr_in Addr;
typedef struct { SOCKET s; u16 port, local; int type; } Guest;
static Guest sockets[64];
static int last_error;
static char bytes[65536];

static Guest *get(u32 h)
{
    if (!h || h > XB_COUNT(sockets) || !sockets[h-1].s) return NULL;
    return &sockets[h-1];
}

static u32 fail(int e) { last_error = e; return ~0u; }
static u32 result(int n) { return n < 0 ? fail(WSAGetLastError()) : (u32)n; }

void ma_sockets_close(void)
{
    for (unsigned i = 0; i < XB_COUNT(sockets); ++i) {
        if (sockets[i].s) closesocket(sockets[i].s);
        sockets[i] = (Guest){0};
    }
}

u16 ma_guest_port(u16 local)
{
    for (unsigned i = 0; i < XB_COUNT(sockets); i++)
        if (sockets[i].s && sockets[i].local == local) return sockets[i].port;
    return local;
}

int xb_local_endpoint(u16 port, int type, Addr *addr)
{
    for (unsigned i = 0; i < XB_COUNT(sockets); i++) {
        Guest *g = sockets+i;
        if (!g->s || g->port != port || g->type != type) continue;
        int n = sizeof *addr;
        return !getsockname(g->s,(struct sockaddr *)addr,&n);
    }
    return 0;
}

static u32 keep(SOCKET s, int type, int accepted)
{
    if (s == INVALID_SOCKET) return fail(WSAGetLastError());
    u_long nonblock = 1;
    Addr a = {0};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int n = sizeof a;
    if (ioctlsocket(s,FIONBIO,&nonblock) ||
        (!accepted && bind(s,(struct sockaddr *)&a,n)) || getsockname(s,(struct sockaddr *)&a,&n)) {
        int e = WSAGetLastError();
        closesocket(s);
        return fail(e);
    }
    for (u32 i = 0; i < XB_COUNT(sockets); i++) {
        if (sockets[i].s) continue;
        sockets[i] = (Guest){s,a.sin_port,a.sin_port,type};
        return i+1;
    }
    closesocket(s);
    return fail(WSAEMFILE);
}

/* Distinct ephemeral sources let recvfrom report the advertising
 * console's XNADDR even before a peer has a channel seat. */
static struct { SOCKET s; u32 ip; u16 port; } beacons[NP_MATCH_ROOMS];

void ma_link_close(void)
{
    for (unsigned i=0; i<XB_COUNT(beacons); ++i)
        if (beacons[i].s) closesocket(beacons[i].s);
    memset(beacons,0,sizeof beacons);
}

void ma_link_receive(const void *buf, u32 size, u32 ip)
{
    Addr local;
    if (!xb_local_endpoint(htons(1001),SOCK_DGRAM,&local)) return;
    for (unsigned i=0; i<XB_COUNT(beacons); ++i) {
        if (beacons[i].s && beacons[i].ip!=ip) continue;
        if (!beacons[i].s) {
            SOCKET s=socket(AF_INET,SOCK_DGRAM,0);
            if (s==INVALID_SOCKET) return;
            Addr src=local;
            src.sin_port=0;
            int n=sizeof src;
            if (bind(s,(struct sockaddr *)&src,n) || getsockname(s,(struct sockaddr *)&src,&n)) {
                closesocket(s);
                return;
            }
            beacons[i].s=s;
            beacons[i].ip=ip;
            beacons[i].port=src.sin_port;
        }
        sendto(beacons[i].s,buf,(int)size,0,(struct sockaddr *)&local,sizeof local);
        return;
    }
}

static void peer(Addr *a, u32 out, u32 size)
{
    if (!out || !size || rd32(size)<sizeof *a) return;
    xb_unroute(a);
    for (unsigned i=0; i<XB_COUNT(beacons); ++i)
        if (beacons[i].s && a->sin_addr.s_addr==htonl(INADDR_LOOPBACK) && a->sin_port==beacons[i].port) {
            a->sin_addr.s_addr=htonl(beacons[i].ip);
            a->sin_port=htons(1001);
            break;
        }
    ma_write(out,a,sizeof *a);
    wr32(size,sizeof *a);
}

static int ready(u32 set, short events)
{
    if (!set) return 0;
    u32 n = rd32(set), count = 0;
    if (n > 64) n = 64;
    for (u32 i = 1; i <= n; ++i) {
        u32 h = rd32(set+4*i);
        Guest *g = get(h);
        if (!g) continue;
        WSAPOLLFD f = {g->s,events,0};
        if (WSAPoll(&f,1,0)>0 && (f.revents & events)) wr32(set+4*++count,h);
    }
    wr32(set,count);
    return (int)count;
}

u32 ma_socket_call(u32 fn, const u32 *a)
{
    Addr addr = {0};
    int n = sizeof addr;
    if (fn == 0x2517ae) return (u32)last_error;
    if (fn == 0x2512c8) {
        int type = a[1] == SOCK_STREAM ? SOCK_STREAM : SOCK_DGRAM;
        return keep(socket(AF_INET,type,0),type,0);
    }
    if (fn == 0x25132f)
        return (u32)(ready(a[1],POLLRDNORM|POLLHUP)+ready(a[2],POLLWRNORM)+ready(a[3],POLLERR));
    if (fn == 0x2517b3) {
        for (u32 i = 1; i <= 64 && i <= rd32(a[1]); i++)
            if (rd32(a[1]+4*i)==a[0]) return 1;
        return 0;
    }
    Guest *g = get(a[0]);
    if (!g) return fail(WSAENOTSOCK);
    SOCKET s = g->s;
    switch (fn) {
    case 0x2512d3: g->s = 0; return result(closesocket(s));
    case 0x2512de: return result(shutdown(s,(int)a[1]));
    case 0x2512e9: {
        u_long val = 0;
        if (a[1] == FIONREAD) {
            if (ioctlsocket(s,FIONREAD,&val)) return fail(WSAGetLastError());
            wr32(a[2],val);
        }
        return 0;
    }
    case 0x2512f4: return 0; /* no ESP or physical adapter socket options */
    case 0x251303:
        if (rd16(a[1]+2)) g->port = (u16)rd16(a[1]+2);
        if (g->type==SOCK_DGRAM && g->port==htons(1001) && !ma_active()) ma_scan();
        return 0;
    case 0x25130e:
        ma_read(&addr,a[1],sizeof addr);
        if (!xb_route(s,&addr)) return fail(WSAEHOSTUNREACH);
        return result(connect(s,(struct sockaddr *)&addr,n));
    case 0x251319: return result(listen(s,(int)a[1]));
    case 0x251324: {
        SOCKET child = accept(s,(struct sockaddr *)&addr,&n);
        if (child != INVALID_SOCKET) peer(&addr,a[1],a[2]);
        return keep(child,SOCK_STREAM,1);
    }
    }
    if (a[2]>sizeof bytes) return fail(WSAEMSGSIZE);
    if (fn == 0x251358 || fn == 0x251372) {
        int flags = (int)(a[3]&MSG_PEEK);
        int got = fn == 0x251358 ? recv(s,bytes,(int)a[2],flags) :
            recvfrom(s,bytes,(int)a[2],flags,(struct sockaddr *)&addr,&n);
        if (got >= 0) {
            ma_write(a[1],bytes,(u32)got);
            if (fn == 0x251372) peer(&addr,a[4],a[5]);
        }
        return result(got);
    }
    ma_read(bytes,a[1],a[2]);
    if (fn == 0x251381) return result(send(s,bytes,(int)a[2],0));
    if (fn != 0x25139b) return fail(WSAEINVAL);
    ma_read(&addr,a[4],sizeof addr);
    if (addr.sin_addr.s_addr==INADDR_BROADCAST && addr.sin_port==htons(1001)) {
        ma_broadcast(bytes,a[2]);
        return a[2];
    }
    if (!xb_route(s,&addr)) return fail(WSAEHOSTUNREACH);
    u32 sent = result(sendto(s,bytes,(int)a[2],0,(struct sockaddr *)&addr,n));
    if (sent != ~0u) xb_tunnel_flush(&addr);
    return sent;
}
