/* Keep the original +2 LAN responder for older clients. Internet
 * metadata travels on the host session socket (xb_net_directory.c). */
#include "xb_net_internal.h"
static void xb_qos_stop(void);
typedef struct { u32 magic, title, nonce, kind; u8 kid[8]; } Query;
typedef struct { Query query; XbRoom room; } RoomReply;
typedef struct { Query query; u8 data[XB_QOS_MAX]; } QosReply;
static SRWLOCK probe_lock = SRWLOCK_INIT;
static SOCKET server = INVALID_SOCKET;
static HANDLE worker, stop;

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
    xb_qos_stop();
    ReleaseSRWLockExclusive(&probe_lock);
}

/* Snapshot input pointers on the calling thread. The worker owns only
 * the result block, and #72 synchronizes with completion before freeing. */
typedef struct {
    u32 qos, event, count;
    ULONGLONG deadline;
    struct { u32 ip; u8 kid[8]; } peer[32];
} Lookup;
static Lookup jobs[32];
static HANDLE wake, resolver;
static SRWLOCK queue = SRWLOCK_INIT;
static int quitting;

static void resolve(Lookup *job)
{
    for (u32 i = 0; i < job->count; ++i) {
        u32 info = job->qos+8+24*i, payload = job->qos+8+24*job->count+i*XB_QOS_MAX;
        int ms = 0;
        XbAdvert ad = {0};
        int found = xb_directory_get(job->peer[i].ip,NULL,&ad,&ms);
        if (!found) {
            AcquireSRWLockShared(&xb_room_lock);
            ad = xb_remote;
            ReleaseSRWLockShared(&xb_room_lock);
            found = ad.listening && !memcmp(job->peer[i].kid,ad.kid,8);
        }
        u16 n = ad.listening && !memcmp(job->peer[i].kid,ad.kid,8) ? ad.size : 0;
        if (!n && found && xb_title == 0x4d5307de && job->count == 1 &&
            job->peer[i].ip-XB_DIR_IP < 32 && GetTickCount64() < job->deadline) {
            int status = xb_qos_remote(job->peer[i].ip,job->peer[i].kid,&ad);
            if (status < 0) return;
            if (status > 0) n = ad.size;
        }
        wr16(info+2,1);
        if (!found) { wr8(info,1); continue; }
        wr16(info+4,1);
        wr16(info+6,n);
        wr32(info+8,n ? payload : 0);
        if (n) memcpy(guest(payload),ad.qos,n);
        u16 ping = (u16)(ms > 65535 ? 65535 : ms > 0 ? ms : 1);
        wr16(info+12,ping);
        wr16(info+14,ping);
        wr32(info+16,10000000);
        wr32(info+20,10000000);
        /* Too Human polls the entry flag directly, before the event. */
        MemoryBarrier();
        wr8(info,n ? 11 : 3);
    }
    MemoryBarrier();
    wr32(job->qos+4,0);
    if (job->event) xb_token_set_event(job->event);
    job->count = 0;
}

static DWORD WINAPI resolve_jobs(void *unused)
{
    (void)unused;
    DWORD timeout = INFINITE;
    while (WaitForSingleObject(wake,timeout) != WAIT_FAILED) {
        timeout = INFINITE;
        AcquireSRWLockExclusive(&queue);
        for (unsigned i = 0; i < XB_COUNT(jobs); ++i)
            if (jobs[i].count) {
                resolve(&jobs[i]);
                if (jobs[i].count) timeout = 15;
            }
        int done = quitting;
        ReleaseSRWLockExclusive(&queue);
        if (done) break;
    }
    return 0;
}

static void xb_qos_stop(void)
{
    AcquireSRWLockExclusive(&queue);
    quitting = 1;
    if (wake) SetEvent(wake);
    ReleaseSRWLockExclusive(&queue);
    if (resolver) {
        WaitForSingleObject(resolver,INFINITE);
        CloseHandle(resolver);
    }
    if (wake) CloseHandle(wake);
    resolver = wake = NULL;
    memset(jobs,0,sizeof jobs);
    quitting = 0;
}

static u32 release(u32 addr)
{
    if (!addr) return WSAEINVAL;
    AcquireSRWLockExclusive(&queue);
    int found = 0;
    for (unsigned i = 0; i < XB_COUNT(jobs); ++i)
        if (jobs[i].qos == addr) {
            memset(jobs+i,0,sizeof jobs[i]);
            found = 1;
            break;
        }
    ReleaseSRWLockExclusive(&queue);
    return found && xb_free_block(addr) ? 0 : WSAEINVAL;
}

u32 xb_probe(unsigned ord, const TcArgs *a)
{
    u32 x = arg(a,1), y = arg(a,2), z = arg(a,3);
    if (ord == 72) return release(x);
    if (ord == 69) {
        u32 flags = arg(a,5);
        if (!valid(x,8) || z > XB_QOS_MAX || (z && !valid(y,z))) return WSAEINVAL;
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
    AcquireSRWLockExclusive(&queue);
    unsigned slot = 0;
    while (slot < XB_COUNT(jobs) && jobs[slot].qos) ++slot;
    if (!wake) wake = CreateEventA(NULL,FALSE,FALSE,NULL);
    if (!resolver && wake) resolver = CreateThread(NULL,0,resolve_jobs,NULL,0,NULL);
    u32 size = 8+(24+XB_QOS_MAX)*count;
    u32 qos = slot < XB_COUNT(jobs) && resolver && !quitting ? xb_alloc_block(size,16) : 0;
    if (!qos) {
        ReleaseSRWLockExclusive(&queue);
        return WSAENOBUFS;
    }
    memset(guest(qos),0,size);
    wr32(qos,count);
    Lookup *job = jobs+slot;
    job->qos = qos;
    job->event = event;
    if (ord == 71) {
        wr8(qos+8,3);
        wr16(qos+10,1);
        wr16(qos+12,1);
    } else {
        wr32(qos+4,count);
        job->count = count;
        job->deadline = GetTickCount64()+8000;
        for (u32 i = 0; i < count; ++i) {
            u32 addr = rd32(y+i*4), kid = rd32(z+i*4);
            if (!valid(addr,36) || !valid(kid,8)) continue;
            job->peer[i].ip = rd32(addr);
            memcpy(job->peer[i].kid,guest(kid),8);
        }
        SetEvent(wake);
    }
    wr32(out,qos);
    if (ord == 71 && event) xb_token_set_event(event);
    ReleaseSRWLockExclusive(&queue);
    return 0;
}
