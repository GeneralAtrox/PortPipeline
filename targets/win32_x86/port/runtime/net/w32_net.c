/* Process-only UDP endpoints. The application owns its local packet
 * rings. No host DNS, sockets, or injection into guest queues. */
#include "w32_history.h"
#include "w32_packs.h"

typedef struct { u32 id,port,nonblocking,stream,listening,broadcast; } Endpoint;
static Endpoint endpoints[64];
static u32 adapter_ready,startup,serial,errors[17],hosts[17];

static void state(Snapshot *s)
{
    SAVE(adapter_ready); SAVE(endpoints); SAVE(startup); SAVE(serial); SAVE(errors); SAVE(hosts);
}

/* WinSock 1.1 clients often import every thunk by ordinal. WS2_32 moved the
 * inet and ioctl ordinals. Named exports share the same local endpoints. */
static u32 ordinal(u32 module,u32 number)
{
    if (module==w_module("dplayx")) {
        if (number==1) return 0x90000000u|A_DirectPlayCreate;
        if (number==2) return 0x90000000u|A_DirectPlayEnumerateA;
        if (number==4) return 0x90000000u|A_DirectPlayLobbyCreateA;
        return 0;
    }
    if (module==w_module("ws2_32")) {
        if (number==10) return 0x90000000u|A_ioctlsocket;
        if (number==11) return 0x90000000u|A_inet_addr;
        if (number==12) return 0x90000000u|A_inet_ntoa;
    } else if (module!=w_module("wsock32")) return 0;
    static const struct { u32 number; WApi api; } exports[]={
        {5,A_getpeername},{7,A_getsockopt},{51,A_gethostbyaddr},{1,A_accept},{13,A_listen},{4,A_connect},{6,A_getsockname},{8,A_htonl},{11,A_inet_ntoa},{14,A_ntohl},
        {16,A_recv},{17,A_recvfrom},{18,A_select},{19,A_send},{21,A_setsockopt},
        {22,A_shutdown},{57,A_gethostname},{151,A___WSAFDIsSet},
        {2,A_bind},{3,A_closesocket},{9,A_htons},{10,A_inet_addr},{12,A_ioctlsocket},
        {15,A_ntohs},{20,A_sendto},{23,A_socket},{52,A_gethostbyname},
        {101,A_WSAAsyncSelect},{112,A_WSASetLastError},{111,A_WSAGetLastError},{115,A_WSAStartup},{116,A_WSACleanup}
    };
    for (u32 i=0;i<sizeof exports/sizeof exports[0];++i)
        if (exports[i].number==number) return 0x90000000u|exports[i].api;
    return 0;
}

const WPack w_pack_net={.state=state,.ordinal=ordinal};

static u32 fail(u32 error)
{
    errors[w_thread->tid-1]=error;
    return UINT32_MAX;
}

static u32 swap(u32 port)
{
    return ((port&255)<<8)|((port>>8)&255);
}

static u32 address(const char *s)
{
    u32 result=0;
    for (u32 i=0;i<4;++i) {
        u32 n=0;
        if (*s<'0' || *s>'9') return UINT32_MAX;
        do {
            n=n*10+(u32)(*s++-'0');
            if (n>255) return UINT32_MAX;
        } while (*s>='0' && *s<='9');
        result|=n<<(8*i);
        if (i<3 && *s++!='.') return UINT32_MAX;
    }
    return *s ? UINT32_MAX : result;
}

static u32 local_host(const char *name)
{
    if (_stricmp(name,"localhost") && strcmp(name,"127.0.0.1")) {
        fail(11001); return 0;
    }
    u32 *host=hosts+w_thread->tid-1;
    if (!*host) *host=w_alloc(48);
    u32 h=*host;
    memset(w_ptr(h,48,1),0,48);
    wr32(h,h+32); wr32(h+4,h+16);
    wr16(h+8,2); wr16(h+10,4); wr32(h+12,h+20);
    wr32(h+20,h+28); wr32(h+28,0x0100007f);
    memcpy(w_ptr(h+32,10,1),"localhost",10);
    return h;
}

static int occupied(u32 port)
{
    for (u32 i=0;i<64;++i) if (endpoints[i].id && endpoints[i].port==port) return 1;
    return 0;
}

u32 w_net(WApi api,const u32 *a)
{
    if (api==A_Netbios) {
        /* Synchronous NCBRESET / NCBASTAT on the single offline adapter. */
        u32 p=a[0];
        if (!w_span(p,64,1)) return 0x23;
        u32 command=rd8(p),status=3;
        if (rd8(p+48)) status=0x23;
        else if (command==0x32) { adapter_ready=1; status=0; }
        else if (command==0x33 && adapter_ready && rd8(p+10)=='*') {
            u32 out=rd32(p+4);
            if (rd16(p+8)<60 || !w_span(out,60,1)) status=1;
            else {
                memset(w_ptr(out,60,1),0,60);
                wr8(out,2); wr8(out+5,1); wr8(out+7,0xfe);
                wr16(p+8,60); status=0;
            }
        }
        wr8(p+1,status); wr8(p+49,status); return status;
    }
    if (api==A_DirectPlayEnumerateA) return a[0] ? 0 : 0x80070057u; /* empty provider list */
    if (api==A_DirectPlayCreate || api==A_DirectPlayLobbyCreateA) {
        if (!a[1]) return 0x80070057u;
        wr32(a[1],0);
        return 0x80004001u; /* E_NOTIMPL */
    }
    if (api==A_WSASetLastError) { fail(a[0]); return 0; }
    if (api==A_InternetQueryOptionA) return w_error(12009);
    if (api==A_htonl || api==A_ntohl) return (swap(a[0])<<16)|swap(a[0]>>16);
    if (api==A_inet_ntoa) {
        char ip[16];
        snprintf(ip,sizeof ip,"%u.%u.%u.%u",a[0]&255,(a[0]>>8)&255,(a[0]>>16)&255,a[0]>>24);
        return w_string(ip);
    }
    if (api==A___WSAFDIsSet) {
        for (u32 i=0;i<rd32(a[1]) && i<64;++i) if (rd32(a[1]+4+4*i)==a[0]) return 1;
        return 0;
    }
    if (api==A_WSAStartup) {
        u32 major=a[0]&255,minor=(a[0]>>8)&255,p=a[1];
        if (!major) return 10092;
        if (!w_span(p,400,1)) return 10014;
        memset(w_ptr(p,400,1),0,400);
        u32 version=major==1 ? (minor ? 0x101 : 1) : major>2 || minor>2 ? 0x202 : 2+256*minor;
        wr16(p,version); wr16(p+2,0x202);
        memcpy(w_ptr(p+4,15,1),"Virtual UDP/IP",15);
        memcpy(w_ptr(p+261,8,1),"Running",8);
        wr16(p+390,64); wr16(p+392,65507);
        ++startup;
        return 0;
    }
    if (api==A_WSAGetLastError) return errors[w_thread->tid-1];
    if (api==A_htons || api==A_ntohs) return swap(a[0]);
    if (api==A_inet_addr) return address(w_str(a[0]));
    if (!startup) { fail(10093); return (api==A_gethostbyname || api==A_gethostbyaddr) ? 0 : UINT32_MAX; }
    if (api==A_WSACreateEvent) return w_sync(A_CreateEventA,(u32[]){0,1,0,0});
    if (api==A_WSACloseEvent || api==A_WSASetEvent || api==A_WSAResetEvent) {
        if (!w_handle(a[0],W_EVENT)) { fail(6); return 0; }
        return w_sync(api==A_WSACloseEvent ? A_CloseHandle : api==A_WSASetEvent ? A_SetEvent : A_ResetEvent,a);
    }
    if (api==A_WSAWaitForMultipleEvents) {
        u32 status=w_concurrency(A_WaitForMultipleObjectsEx,a);
        return status==UINT32_MAX ? fail(rd32(w_thread->teb+52)) : status;
    }
    if (api==A_WSACleanup) {
        if (!--startup) memset(endpoints,0,sizeof endpoints);
        return 0;
    }
    if (api==A_gethostbyaddr) {
        if (a[1]==4 && a[2]==2 && w_span(a[0],4,0) && rd32(a[0])==0x0100007f) return local_host("localhost");
        fail(11001); return 0;
    }
    if (api==A_gethostbyname) return local_host(a[0] ? w_str(a[0]) : "localhost");
    if (api==A_gethostname) {
        if (a[1]<10) return fail(10014);
        memcpy(w_ptr(a[0],10,1),"localhost",10); return 0;
    }
    if (api==A_select) {
        for (u32 i=1;i<4;++i) if (a[i]) wr32(a[i],0);
        if (a[4]) w_advance(rd32(a[4])*1000+rd32(a[4]+4)/1000);
        return 0;
    }
    if (api==A_socket || api==A_WSASocketA || api==A_WSASocketW) {
        if (a[0]!=2) return fail(10047);
        if (a[1]!=2 && a[1]!=1) return fail(10044);
        if (a[2] && a[2]!=(a[1]==1 ? 6u : 17u)) return fail(10043);
        for (u32 i=0;i<64;++i) if (!endpoints[i].id) {
            endpoints[i]=(Endpoint){0x73000000u+(++serial),0,0,a[1]==1,0,0};
            return endpoints[i].id;
        }
        return fail(10024);
    }
    Endpoint *e=NULL;
    for (u32 i=0;i<64;++i) if (a[0] && endpoints[i].id==a[0]) e=endpoints+i;
    if (!e) return fail(10038);
    if (api==A_WSAEnumNetworkEvents) {
        if (!w_span(a[2],44,1)) return fail(10014);
        if (a[1] && (!w_handle(a[1],W_EVENT) || !w_sync(A_ResetEvent,a+1))) return fail(6);
        memset(w_ptr(a[2],44,1),0,44); return 0; /* no route on the offline adapter */
    }
    if (api==A_WSAEventSelect) {
        if (a[2]) return fail(10045); /* no network event delivery */
        e->nonblocking=1; return 0;
    }
    if (api==A_getpeername) return fail(10057);
    if (api==A_getsockopt) {
        if (a[1]!=65535 || (a[2]!=32 && a[2]!=0x1008)) return fail(10042);
        if (!w_span(a[4],4,1) || rd32(a[4])<4 || !w_span(a[3],4,1)) return fail(10014);
        wr32(a[3],a[2]==32 ? e->broadcast : e->stream ? 1u : 2u); wr32(a[4],4); return 0;
    }
    if (api==A_closesocket) { e->id=0; return 0; }
    if (api==A_ioctlsocket) {
        if (a[1]!=0x8004667e) return fail(10022);
        if (!w_span(a[2],4,0)) return fail(10014);
        e->nonblocking=!!rd32(a[2]); return 0;
    }
    if (api==A_getsockname) {
        if (!a[2] || rd32(a[2])<16 || !a[1]) return fail(10014);
        memset(w_ptr(a[1],16,1),0,16); wr16(a[1],2); wr16(a[1]+2,swap(e->port)); wr32(a[2],16); return 0;
    }
    if (api==A_recv || api==A_recvfrom || api==A_WSARecv) return fail(10035);
    if (api==A_listen || api==A_accept) {
        if (!e->stream) return fail(10045);
        if (!e->port) return fail(10022);
        if (api==A_accept) return fail(e->listening ? 10035 : 10022);
        e->listening=1; return 0;
    }
    if (api==A_setsockopt) {
        if (a[1]!=65535 || a[2]!=32 || e->stream) return fail(10042);
        if (a[4]<4 || !w_span(a[3],4,0)) return fail(10014);
        e->broadcast=!!rd32(a[3]); return 0;
    }
    if (api!=A_bind && api!=A_sendto && api!=A_connect) return fail(10051);
    u32 p=api==A_sendto ? a[4] : a[1],n=api==A_sendto ? a[5] : a[2];
    if (n<16 || !w_span(p,16,0)) return fail(10014);
    if (rd16(p)!=2) return fail(10047);
    u32 port=swap(rd16(p+2)),ip=rd32(p+4);
    if (api==A_bind) {
        if (e->port) return fail(10022);
        if (ip && ip!=0x0100007f) return fail(10049);
        if (!port) { port=49152; while (occupied(port)) ++port; }
        if (occupied(port)) return fail(10048);
        e->port=port; return 0;
    }
    if (ip!=0x0100007f) return fail(10051);
    if (api==A_connect) return fail(10061);
    if (a[2]>65507) return fail(10040);
    if (a[2] && !w_span(a[1],a[2],0)) return fail(10014);
    return a[2];
}

/* No host RAS, modem, WinINet handle or Internet session. */
u32 w_offline(WApi api,const u32 *a)
{
    switch (api) {
    case A_IsNetworkAlive: if (a[0]) wr32(a[0],0); return w_error(0);
    case A_InternetGetConnectedState: if (a[0]) wr32(a[0],0x20); return 0;
    case A_RasEnumEntriesA:
        if (!a[3] || !a[4]) return 87;
        wr32(a[3],0); wr32(a[4],0); return 0;
    case A_RasEnumConnections: case A_RasEnumConnectionsA: case A_RasEnumDevices: case A_RasEnumDevicesA:
        if (!a[1] || !a[2]) return 87;
        wr32(a[1],0); wr32(a[2],0); return 0;
    case A_InternetSetStatusCallback: case A_InternetSetFilePointer: w_error(6); return UINT32_MAX;
    case A_InternetErrorDlg: return 1223;
    case A_InternetReadFile: case A_InternetWriteFile: if (a[3]) wr32(a[3],0); break;
    case A_InternetQueryDataAvailable: if (a[1]) wr32(a[1],0); break;
    default: break;
    }
    return w_error(12029);
}
