/* Translate the Xenon socket ABI. NetDll's caller argument is absent for
 * inet_addr, last-error, event functions (#29..33) and __WSAFDIsSet. */
#include "xb_net_internal.h"

static __declspec(thread) u32 last_error;
static SRWLOCK sockets_lock = SRWLOCK_INIT;
static SOCKET sockets[256];
#define SOCKET_BASE 0x7f100000u
static SOCKET lookup(u32 token)
{
    unsigned i = token - SOCKET_BASE;
    AcquireSRWLockShared(&sockets_lock);
    SOCKET s = i < XB_COUNT(sockets) ? sockets[i] : 0;
    ReleaseSRWLockShared(&sockets_lock);
    return s ? s : INVALID_SOCKET;
}

static int store_socket(SOCKET s)
{
    if (s == INVALID_SOCKET) return -1;
    AcquireSRWLockExclusive(&sockets_lock);
    for (unsigned i = 0; i < XB_COUNT(sockets); ++i) {
        if (sockets[i]) continue;
        sockets[i] = s;
        ReleaseSRWLockExclusive(&sockets_lock);
        return (int)(SOCKET_BASE+i);
    }
    ReleaseSRWLockExclusive(&sockets_lock);
    closesocket(s);
    WSASetLastError(WSAEMFILE);
    return -1;
}

static int fail(int error)
{
    WSASetLastError(error);
    return -1;
}

typedef struct sockaddr_in Addr;

/* A wildcard listener can be shadowed by a system service bound to
 * 127.0.0.1 on the same port (Soulcalibur IV, TCP 1001). Give the
 * title its own loopback address while retaining its guest port. */
static u32 title_loopback(void)
{
    return htonl(0x7f360000u | (GetCurrentProcessId() & 0xffffu));
}

/* Only deliver tunneled traffic to an actual title socket. */
int xb_local_endpoint(u16 port, int type, Addr *out)
{
    int found = 0;
    AcquireSRWLockShared(&sockets_lock);
    for (unsigned i = 0; i < XB_COUNT(sockets); ++i) {
        SOCKET s = sockets[i];
        int len = sizeof *out, v, n = sizeof v;
        if (!s || getsockname(s,(struct sockaddr *)out,&len) || out->sin_port != port ||
            getsockopt(s,SOL_SOCKET,SO_TYPE,(char *)&v,&n) || v != type) continue;
        if (type == SOCK_STREAM && (getsockopt(s,SOL_SOCKET,SO_ACCEPTCONN,(char *)&v,&n) || !v)) continue;
        if (!out->sin_addr.s_addr) out->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        found = 1;
        break;
    }
    ReleaseSRWLockShared(&sockets_lock);
    return found;
}
static int load_addr(Addr *addr, u32 p, u32 size)
{
    if (size < 16 || !valid(p,16) || rd16(p) != AF_INET) return 0;
    addr->sin_family = AF_INET;
    addr->sin_port = htons(rd16(p+2));
    addr->sin_addr.s_addr = htonl(rd32(p+4));
    return 1;
}

static void save_addr(const Addr *source, u32 p, u32 size)
{
    if (!p) return;
    Addr copy = *source;
    xb_unroute(&copy);
    const Addr *addr = &copy;
    wr16(p, AF_INET);
    wr16(p+2, ntohs(addr->sin_port));
    wr32(p+4, ntohl(addr->sin_addr.s_addr));
    wr64(p+8, 0);
    if (size) wr32(size,16);
}

/* Winsock owns all pointed-to storage while pending. The guest's 20-byte
 * OVERLAPPED cannot hold Win64 pointers. Retire requests before socket-close. */
typedef struct {
    WSAOVERLAPPED ov;
    SOCKET s;
    u32 key, from, from_len;
    Addr addr;
    int size;
    DWORD flags, bytes;
} Request;
static Request pending[128];
static SRWLOCK io_lock = SRWLOCK_INIT;

static int finish(Request *r, int wait, u32 bytes, u32 flags)
{
    BOOL ok = WSAGetOverlappedResult(r->s,&r->ov,&r->bytes,wait,&r->flags);
    int err = ok ? 0 : WSAGetLastError();
    if (err == WSA_IO_INCOMPLETE) return fail(err);
    if (ok) {
        if (bytes) wr32(bytes,r->bytes);
        if (flags) wr32(flags,r->flags);
        save_addr(&r->addr,r->from,r->from_len);
    }
    wr32(r->key+4,r->bytes);
    wr32(r->key+8,r->flags);
    wr32(r->key,(u32)err);
    r->key = 0;
    return ok ? 0 : fail(err);
}

static int get_result(SOCKET s, const TcArgs *a)
{
    u32 key = arg(a,2), bytes = arg(a,3), flags = arg(a,5);
    if (s == INVALID_SOCKET) return fail(WSAENOTSOCK);
    if (!valid(key,20)) return fail(WSAEFAULT);
    AcquireSRWLockExclusive(&io_lock);
    for (unsigned i = 0; i < XB_COUNT(pending); ++i) {
        Request *r = pending+i;
        if (r->key != key || r->s != s) continue;
        if (arg(a,4) && !HasOverlappedIoCompleted(&r->ov)) {
            /* A close or cancellation must be able to wake this waiter. */
            HANDLE h = r->ov.hEvent ? r->ov.hEvent : (HANDLE)s;
            ReleaseSRWLockExclusive(&io_lock);
            if (WaitForSingleObject(h,INFINITE) != WAIT_OBJECT_0) return fail(WSA_OPERATION_ABORTED);
            AcquireSRWLockExclusive(&io_lock);
            if (r->key != key || r->s != s) break;
        }
        int rc = finish(r,0,bytes,flags);
        int error = WSAGetLastError();
        ReleaseSRWLockExclusive(&io_lock);
        return rc ? fail(error) : 0;
    }
    ReleaseSRWLockExclusive(&io_lock);
    if (rd32(key)) return fail((int)rd32(key));
    if (bytes) wr32(bytes,rd32(key+4));
    if (flags) wr32(flags,rd32(key+8));
    return 0;
}

static int scatter(SOCKET s, unsigned ord, const TcArgs *a)
{
    WSABUF vec[64];
    u32 b = arg(a,2), n = arg(a,3), bytes = arg(a,4), f = arg(a,5);
    int sending = ord >= 23, addressed = ord == 21 || ord == 25;
    u32 addr = addressed ? arg(a,6) : 0, len = addressed ? arg(a,7) : 0;
    u32 key = arg(a,addressed ? 8 : 6);
    if (!n || n > XB_COUNT(vec) || !valid(b,n*8) || (key && !valid(key,20)) ||
        (addr && !valid(addr,16)) || (!sending && addr && !valid(len,4))) return fail(WSAEFAULT);
    for (unsigned i = 0; i < n; ++i,b+=8) {
        vec[i].len = rd32(b);
        if (vec[i].len && !valid(rd32(b+4),vec[i].len)) return fail(WSAEFAULT);
        vec[i].buf = (char *)guest(rd32(b+4));
    }
    Request local = {0}, *r = &local;
    if (sending && addr && !load_addr(&local.addr,addr,len)) return fail(WSAEFAULT);
    if (sending && addr && !xb_route(s,&local.addr)) return fail(WSAENOBUFS);
    if (key) {
        AcquireSRWLockExclusive(&io_lock);
        for (unsigned i = 0; i < XB_COUNT(pending); ++i) {
            if (pending[i].key == key) {
                if (!HasOverlappedIoCompleted(&pending[i].ov)) { r = &local; break; }
                r = pending+i;
                break;
            }
            if (!pending[i].key) r = pending+i;
        }
        if (r == &local) { ReleaseSRWLockExclusive(&io_lock); return fail(WSAENOBUFS); }
        *r = local;
        r->ov.hEvent = xb_net_event(rd32(key+16));
        r->key = key;
        r->s = s;
        wr32(key,WSA_IO_PENDING);
    }
    r->size = sizeof r->addr;
    r->flags = sending ? f : f ? rd32(f) : 0;
    if (!sending) r->from = addr, r->from_len = len;
    struct sockaddr *sa = addr ? (struct sockaddr *)&r->addr : NULL;
    WSAOVERLAPPED *ov = key ? &r->ov : NULL;
    for (u32 i = 0, at = arg(a,2); !sending && i < n; ++i, at += 8)   /* the kernel writes the guest's buffers when it completes (overlapped) or now */
        xb_mem_host_async(rd32(at+4),rd32(at));
    int rc = sending ? WSASendTo(s,vec,n,&r->bytes,r->flags,sa,addr ? r->size : 0,ov,NULL)
                     : WSARecvFrom(s,vec,n,&r->bytes,&r->flags,sa,addr ? &r->size : NULL,ov,NULL);
    int err = rc ? WSAGetLastError() : 0;
    if (sending && addr && (!err || err == WSA_IO_PENDING)) xb_flush_send(&local.addr);
    if (!rc) {
        if (bytes) wr32(bytes,r->bytes);
        if (!sending && f) wr32(f,r->flags);
        save_addr(&r->addr,r->from,r->from_len);
    }
    if (key) {
        if (err != WSA_IO_PENDING) {
            wr32(key+4,r->bytes);
            wr32(key+8,r->flags);
            wr32(key,(u32)err);
            r->key = 0;
        }
        ReleaseSRWLockExclusive(&io_lock);
    }
    return rc ? fail(err) : 0;
}

static int close_socket(u32 token, SOCKET s)
{
    if (s == INVALID_SOCKET) return fail(WSAENOTSOCK);
    AcquireSRWLockExclusive(&sockets_lock);
    sockets[token-SOCKET_BASE] = 0;
    ReleaseSRWLockExclusive(&sockets_lock);
    AcquireSRWLockExclusive(&io_lock);
    CancelIoEx((HANDLE)s,NULL);
    for (unsigned i = 0; i < XB_COUNT(pending); ++i)
        if (pending[i].key && pending[i].s == s) finish(pending+i,1,0,0);
    ReleaseSRWLockExclusive(&io_lock);
    return closesocket(s);
}

static int select_sets(const TcArgs *a)
{
    fd_set sets[3] = {0}, *list[3] = {0};
    struct timeval tv;
    u32 timeout = arg(a,5);
    if (timeout) tv.tv_sec = (long)rd32(timeout), tv.tv_usec = (long)rd32(timeout+4);
    for (unsigned i = 0; i < 3; ++i) {
        u32 p = arg(a,2+i);
        if (!p) continue;
        list[i] = &sets[i];
        if (rd32(p) > FD_SETSIZE) return fail(WSAEINVAL);
        for (unsigned j = 0; j < rd32(p); ++j) {
            SOCKET s = lookup(rd32(p+4+4*j));
            FD_SET(s,list[i]);
        }
    }
    int rc = select(0,list[0],list[1],list[2],timeout ? &tv : NULL);
    if (rc >= 0) for (unsigned i = 0; i < 3; ++i) {
        u32 p = arg(a,2+i), n = 0;
        if (!p) continue;
        for (unsigned j = 0; j < rd32(p); ++j) {
            u32 token = rd32(p+4+4*j);
            if (FD_ISSET(lookup(token),list[i])) wr32(p+4+4*n++,token);
        }
        wr32(p,n);
    }
    return rc;
}

static int socket_call(unsigned ord, const TcArgs *a)
{
    u32 c = arg(a,0), t = arg(a,1), x = arg(a,2), y = arg(a,3);
    u32 z = arg(a,4), p = arg(a,5), len = arg(a,6);
    SOCKET s = lookup(t);
    Addr addr = {0};
    struct sockaddr *sa = (struct sockaddr *)&addr;
    int rc, size = sizeof addr;
    switch (ord) {
    case 1: case 36:
        if (x) {
            memset(guest(x),0,400);
            wr16(x,(u16)t);
            wr16(x+2,0x202);
            wr16(x+390,256);
            wr16(x+392,65507);
        }
        return 0;
    case 2: return 0;
    case 3:
        if (t != AF_INET || (x != SOCK_STREAM && x != SOCK_DGRAM)) return fail(WSAEAFNOSUPPORT);
        return store_socket(socket(AF_INET,(int)x,y == 254 ? IPPROTO_UDP : (int)y));
    case 4: return close_socket(t,s);
    case 5: return shutdown(s,(int)x);
    case 6: {
        u_long v = rd32(y);
        rc = ioctlsocket(s,(long)x,&v);
        if (!rc) wr32(y,v);
        return rc;
    }
    case 7: case 8: {
        if (y == 0x5801 || y == 0x5802) return 0;
        int n = (int)(ord == 7 ? p : rd32(p));
        if (n < 1 || !valid(z,(u32)n)) return fail(WSAEFAULT);
        u32 v = n == 4 && ord == 7 ? rd32(z) : 0;
        char *data = n == 4 ? (char *)&v : (char *)guest(z);
        if (ord == 7) return setsockopt(s,(int)x,(int)y,data,n);
        if (data != (char *)&v) xb_mem_host_write(z,(u32)n,1);
        rc = getsockopt(s,(int)x,(int)y,data,&n);
        if (data != (char *)&v) xb_mem_host_write(z,0,0);
        if (!rc) { if (data == (char *)&v) wr32(z,v); wr32(p,(u32)n); }
        return rc;
    }
    case 9: case 10: case 14:
        if (ord == 14) rc = store_socket(accept(s,sa,&size));
        else rc = ord == 9 ? getsockname(s,sa,&size) : getpeername(s,sa,&size);
        if (ord == 9 && addr.sin_addr.s_addr == title_loopback()) addr.sin_addr.s_addr = INADDR_ANY;
        if (rc >= 0) save_addr(&addr,x,y);
        return rc;
    case 11: case 12:
        if (!load_addr(&addr,x,y)) return fail(WSAEFAULT);
        if (ord == 11 && addr.sin_addr.s_addr == INADDR_ANY && addr.sin_port) {
            int type, n = sizeof type;
            if (!getsockopt(s,SOL_SOCKET,SO_TYPE,(char *)&type,&n) && type == SOCK_STREAM)
                addr.sin_addr.s_addr = title_loopback();
        }
        if (ord == 12) {
            Addr local;
            int type, n = sizeof type;
            if (addr.sin_addr.s_addr == htonl(INADDR_LOOPBACK) &&
                !getsockopt(s,SOL_SOCKET,SO_TYPE,(char *)&type,&n) && type == SOCK_STREAM &&
                xb_local_endpoint(addr.sin_port,type,&local) && local.sin_addr.s_addr == title_loopback())
                addr = local;
            else if (!xb_route(s,&addr)) return fail(WSAENOBUFS);
        }
        return ord == 11 ? bind(s,sa,size) : connect(s,sa,size);
    case 13: return listen(s,(int)x);
    case 15: return select_sets(a);
    case 16: return get_result(s,a);
    case 17:
        if (s == INVALID_SOCKET) return fail(WSAENOTSOCK);
        return CancelIoEx((HANDLE)s,NULL) || GetLastError() == ERROR_NOT_FOUND ? 0 : -1;
    case 19: case 21: case 23: case 25: return scatter(s,ord,a);
    case 18: case 20: case 22: case 24: {
        if (y && (!valid(x,y) || y > INT_MAX)) return fail(WSAEFAULT);
        char *data = (char *)guest(x);
        if (ord == 22) return send(s,data,(int)y,(int)z);
        if (ord == 18) { xb_mem_host_write(x,y,1); rc = recv(s,data,(int)y,(int)z); xb_mem_host_write(x,y,0); return rc; }
        if (ord == 24) {
            if (!load_addr(&addr,p,len)) return fail(WSAEFAULT);
            if (!xb_route(s,&addr)) return fail(WSAENOBUFS);
            rc = sendto(s,data,(int)y,(int)z,sa,size);
            if (rc >= 0) xb_flush_send(&addr);
            return rc;
        }
        xb_mem_host_write(x,y,1);
        rc = recvfrom(s,data,(int)y,(int)z,sa,&size);
        xb_mem_host_write(x,y,0);
        if (rc >= 0) save_addr(&addr,p,len);
        return rc;
    }
    case 27: return (int)last_error;
    case 28: last_error = c; return 0;
    case 29: {
        HANDLE h = WSACreateEvent();
        return h ? (int)xb_net_token(h) : 0;
    }
    case 30: return xb_net_event(c) && !xb_net_close(c);
    case 31: return WSASetEvent(xb_net_event(c));
    case 32: return WSAResetEvent(xb_net_event(c));
    case 33: {
        HANDLE events[WSA_MAXIMUM_WAIT_EVENTS];
        if (!c || c > XB_COUNT(events)) return fail(WSAEINVAL);
        for (u32 i = 0; i < c; ++i) events[i] = xb_net_event(rd32(t+4*i));
        return (int)WSAWaitForMultipleEvents(c,events,(BOOL)x,y,(BOOL)z);
    }
    case 34:
        for (u32 i = 0; i < rd32(t) && i < FD_SETSIZE; ++i)
            if (rd32(t+4+4*i) == c) return 1;
        return 0;
    case 35: return WSAEventSelect(s,xb_net_event(x),(long)y);
    }
    return fail(WSAEINVAL);
}

int xb_sockets(unsigned ord, const TcArgs *a, u64 *result)
{
    if (ord == 26) {
        IN_ADDR ip;
        *result = inet_pton(AF_INET,(const char *)guest(arg(a,0)),&ip) == 1 ? ntohl(ip.s_addr) : INADDR_NONE;
        return 1;
    }
    int rc = socket_call(ord,a);
    if (rc == -1 || (!rc && ord >= 29 && ord <= 32)) last_error = (u32)WSAGetLastError();
    *result = ord == 16 ? (u64)(rc == 0) : XB_STATUS(rc);
    return 1;
}
