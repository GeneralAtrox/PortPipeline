/* np_discover owns port+1. A separate request socket at +2 carries the
 * fixed-width session data and XNet QoS, scoped by title and session key ID. */
#include "xb_net_internal.h"
#include "console.h"

typedef struct { u32 magic, title, nonce, kind; u8 kid[8]; } Query;
typedef struct { Query query; XbRoom room; } RoomReply;
typedef struct { Query query; u8 data[XB_QOS_MAX]; } QosReply;
static SRWLOCK probe_lock = SRWLOCK_INIT;
static SOCKET server = INVALID_SOCKET;
static HANDLE worker, stop;
static NpDiscovery *scanner;
static volatile LONG sequence;

static int room_ok(const XbRoom *room)
{
    static const u8 empty[8] = {0};
    return room->nctx <= 16 && room->nprop <= 16 && memcmp(room->info,empty,8);
}

static DWORD WINAPI respond(void *context)
{
    HANDLE events[2] = {stop,context};
    while (WaitForMultipleObjects(2,events,FALSE,INFINITE) == WAIT_OBJECT_0+1) {
        WSANETWORKEVENTS ne;
        WSAEnumNetworkEvents(server,events[1],&ne);
        for (int i = 0; i < 32; ++i) {
            struct sockaddr_in addr;
            int size = sizeof addr;
            Query q;
            int n = recvfrom(server,(char *)&q,sizeof q,0,(struct sockaddr *)&addr,&size);
            if (n < 0) break;
            if (n != sizeof q || q.magic != 0x32584250 || q.title != xb_title) continue;
            union { RoomReply room; QosReply qos; } reply = {0};
            int bytes = 0;
            AcquireSRWLockShared(&xb_room_lock);
            if (q.kind == 1 && room_ok(&xb_host.room)) {
                reply.room.query = q;
                reply.room.room = xb_host.room;
                bytes = sizeof(RoomReply);
            } else if (q.kind == 2 && xb_host.listening && !memcmp(q.kid,xb_host.kid,8)) {
                reply.qos.query = q;
                memcpy(reply.qos.data,xb_host.qos,xb_host.size);
                bytes = sizeof q + xb_host.size;
            }
            ReleaseSRWLockShared(&xb_room_lock);
            if (bytes) sendto(server,(char *)&reply,bytes,0,(struct sockaddr *)&addr,size);
        }
    }
    WSACloseEvent(events[1]);
    return 0;
}

int xb_probe_start(void)
{
    AcquireSRWLockExclusive(&probe_lock);
    if (!worker) {
        struct sockaddr_in addr = {0};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(XB_NP_PORT+2);
        server = socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);
        stop = CreateEventA(NULL,TRUE,FALSE,NULL);
        HANDLE event = WSACreateEvent();
        if (stop && event && server != INVALID_SOCKET &&
            !bind(server,(struct sockaddr *)&addr,sizeof addr) && !WSAEventSelect(server,event,FD_READ))
            worker = CreateThread(NULL,0,respond,event,0,NULL);
        if (!worker) {
            if (server != INVALID_SOCKET) closesocket(server);
            if (event) WSACloseEvent(event);
            if (stop) CloseHandle(stop);
        }
    }
    int ok = worker != NULL;
    ReleaseSRWLockExclusive(&probe_lock);
    return ok;
}

void xb_probe_stop(void)
{
    AcquireSRWLockExclusive(&probe_lock);
    if (worker) {
        SetEvent(stop);
        WaitForSingleObject(worker,INFINITE);
        CloseHandle(worker);
        CloseHandle(stop);
        closesocket(server);
        worker = NULL;
    }
    np_discover_close(scanner);
    scanner = NULL;
    ReleaseSRWLockExclusive(&probe_lock);
}

static int request(u32 ip, const u8 *kid, void *reply, int capacity, DWORD timeout)
{
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(XB_NP_PORT+2);
    addr.sin_addr.s_addr = htonl(ip);
    Query q = {0x32584250,xb_title,(u32)InterlockedIncrement(&sequence),kid ? 2u : 1u,{0}};
    if (kid) memcpy(q.kid,kid,8);
    SOCKET s = socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);
    if (s == INVALID_SOCKET) return -1;
    int n = -1;
    if (!setsockopt(s,SOL_SOCKET,SO_RCVTIMEO,(const char *)&timeout,sizeof timeout) &&
        !connect(s,(struct sockaddr *)&addr,sizeof addr) &&
        send(s,(const char *)&q,sizeof q,0) == sizeof q)
        n = recv(s,reply,capacity,0);
    closesocket(s);
    return n >= (int)sizeof q && !memcmp(reply,&q,sizeof q) ? n : -1;
}

int xb_find_rooms(XbRoom *rooms, int capacity)
{
    int count = 0;
    AcquireSRWLockShared(&xb_room_lock);
    if (capacity && room_ok(&xb_remote.room)) rooms[count++] = xb_remote.room;
    ReleaseSRWLockShared(&xb_room_lock);
    NpRoom peers[32];
    AcquireSRWLockExclusive(&probe_lock);
    if (!scanner) scanner = np_discover_open(XB_NP_PORT,0);
    int n = np_discover_poll(scanner,peers,32);
    if (!n && scanner) {
        WaitForSingleObject(np_discover_event(scanner),120);
        n = np_discover_poll(scanner,peers,32);
    }
    ReleaseSRWLockExclusive(&probe_lock);
    ULONGLONG until = GetTickCount64()+240;
    for (int i = 0; i < n && count < capacity && GetTickCount64() < until; ++i) {
        char *colon = strchr(peers[i].address,':');
        IN_ADDR ip;
        RoomReply reply;
        if (!colon || strcmp(peers[i].game,port_console.game)) continue;
        *colon = 0;
        if (inet_pton(AF_INET,peers[i].address,&ip) != 1 ||
            request(ntohl(ip.s_addr),NULL,&reply,sizeof reply,60) != sizeof reply ||
            !room_ok(&reply.room)) continue;
        int j = 0;
        while (j < count && memcmp(rooms[j].info,reply.room.info,8)) ++j;
        if (j == count) rooms[count++] = reply.room;
    }
    return count;
}

static void probe_one(u32 addr, u32 kid, u32 info, u32 payload)
{
    QosReply reply;
    ULONGLONG start = GetTickCount64();
    int bytes = request(rd32(addr),guest(kid),&reply,sizeof reply,100);
    u16 ms = (u16)(GetTickCount64()-start);
    if (bytes < 0) {
        AcquireSRWLockShared(&xb_room_lock);
        if (xb_remote.listening && !memcmp(xb_remote.kid,guest(kid),8)) {
            memcpy(reply.data,xb_remote.qos,xb_remote.size);
            bytes = sizeof(Query)+xb_remote.size;
        }
        ReleaseSRWLockShared(&xb_room_lock);
    }
    wr8(info,1);
    wr16(info+2,1);
    if (bytes < 0) return;
    u16 n = (u16)(bytes-sizeof(Query));
    wr8(info,n ? 11 : 3);
    wr16(info+4,1);
    wr16(info+6,n);
    wr32(info+8,n ? payload : 0);
    memcpy(guest(payload),reply.data,n);
    wr16(info+12,ms ? ms : 1);
    wr16(info+14,ms ? ms : 1);
    wr32(info+16,10000000);
    wr32(info+20,10000000);
}

u32 xb_probe(unsigned ord, const TcArgs *a)
{
    u32 x = arg(a,1), y = arg(a,2), z = arg(a,3);
    if (ord == 72) return xb_free_block(x) ? 0 : WSAEINVAL;
    if (ord == 69) {
        u32 flags = arg(a,5);
        if (!valid(x,8) || z > XB_QOS_MAX || (z && !valid(y,z))) return WSAEINVAL;
        if ((flags & 1) && !xb_probe_start()) return WSAEADDRINUSE;
        AcquireSRWLockExclusive(&xb_room_lock);
        memcpy(xb_host.kid,guest(x),8);
        if (flags & 1) xb_host.listening = 1;
        if (flags & 4) {
            memset(xb_host.qos,0,XB_QOS_MAX);
            if (z) memcpy(xb_host.qos,guest(y),z);
            xb_host.size = (u16)z;
        }
        if (flags & 18) xb_host.listening = 0;
        if (flags & 16) xb_host.size = 0;
        ReleaseSRWLockExclusive(&xb_room_lock);
        return 0;
    }
    u32 count = ord == 71 ? 1 : x, event = ord == 71 ? y : arg(a,11), out = ord == 71 ? z : arg(a,12);
    if (!count || count > 32 || !valid(out,4) ||
        (ord == 70 && (!valid(y,count*4) || !valid(z,count*4)))) return WSAEINVAL;
    u32 size = 8+(24+XB_QOS_MAX)*count;
    u32 qos = xb_alloc_block(size,16);
    if (!qos) return WSAENOBUFS;
    memset(guest(qos),0,size);
    wr32(qos,count);
    for (unsigned i = 0; i < count; ++i) {
        u32 info = qos+8+24*i;
        if (ord == 71) { wr8(info,3); wr16(info+2,1); wr16(info+4,1); }
        else {
            u32 addr = rd32(y+i*4), kid = rd32(z+i*4);
            if (valid(addr,36) && valid(kid,8)) probe_one(addr,kid,info,qos+8+24*count+i*XB_QOS_MAX);
            else wr8(info,1);
        }
    }
    wr32(out,qos);
    if (event) xb_token_set_event(event);
    return 0;
}
