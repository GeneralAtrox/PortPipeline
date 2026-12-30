/* Pure literal/NLS conversions only. Never call the host resolver, proxy
   discovery, interface enumeration, ICMP or transport APIs. */
#include "extensions.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <winternl.h>
#include <ip2string.h>
#include <iphlpapi.h>
#pragma comment(lib,"ntdll.lib")
#pragma comment(lib,"normaliz.lib")

typedef struct Lookup {u64 id,over,out,list,event;u32 result;} Lookup;
typedef struct Address {
    Lookup pending[16];
    u64 text[WORKERS64+1],proto[WORKERS64+1];
    u32 serial,icmp;
} Address;
_Static_assert(sizeof(ADDRINFOEXW)==72 && offsetof(ADDRINFOEXW,ai_next)==64,"x64 address");
static void release(Machine *m,u64 p)
{
    while(p){u64 next=GET(p+64,8);w_free(m,p);p=next;}
}
static void complete(Machine *m,Lookup *q,int cancel)
{
    if(cancel){release(m,q->list);q->list=0;q->result=WSA_E_CANCELLED;}
    PUT(q->out,8,q->list);PUT(q->over,8,q->result);
    if(q->event) PUT(q->event,4,1);
    memset(q,0,sizeof *q);
}
void w_finish_dns(Machine *m)
{
    u64 tab=GET(m->d.scratch+W_EXTRAS,8);
    if(!tab || !GET(tab+8*X_ADDR,8)) return;
    Address *s=extension(m,X_ADDR,sizeof *s);
    for(int j=0;j<16;j++) if(s->pending[j].id) complete(m,s->pending+j,0);
}
static u32 lookup(Machine *m,Address *s)
{
    u64 node=A(0),service=A(1),hint=A(4),out=A(5),over=A(7),handle=A(9);
    if(!out) return WSAEFAULT;
    PUT(out,8,0);
    if(handle) PUT(handle,8,0);
    u64 event=over?GET(over+24,8):0;
    if(event && (event<HEAP64 || event>m->d.brk-8 || (event&15))) return WSA_INVALID_HANDLE;
    if(A(8)) return WSAEOPNOTSUPP; /* No completion routine on this provider. */
    u32 family=hint?(u32)GET(hint+4,4):0;
    if(family && family!=2 && family!=23) return WSAEAFNOSUPPORT;
    int local=node && !_wcsicmp(w_wide(m,node),L"localhost");
    unsigned long port=0;
    if(service){
        wchar_t *end;
        port=wcstoul(w_wide(m,service),&end,10);
        if(*end || port>65535) return WSATYPE_NOT_FOUND;
    }
    if(!node && !service) return WSAHOST_NOT_FOUND;
    u64 list=0;
    for(u32 f=2;f<=23;f+=21){
        if(family && family!=f) continue;
        SOCKADDR_INET sa={0};
        sa.si_family=(USHORT)f;
        if(!node || local){
            if(node || !hint || !(GET(hint,4)&AI_PASSIVE)){
                if(f==2) sa.Ipv4.sin_addr.s_addr=0x0100007f;
                else sa.Ipv6.sin6_addr.u.Byte[15]=1;
            }
        }else{
            const wchar_t *end=NULL,*text=w_wide(m,node);
            if((f==2?RtlIpv4StringToAddressW(text,1,&end,&sa.Ipv4.sin_addr):
                     RtlIpv6StringToAddressW(text,&end,&sa.Ipv6.sin6_addr)) || !end || *end) continue;
        }
        sa.Ipv4.sin_port=_byteswap_ushort((u16)port);
        u32 len=f==2?16:28;
        u64 p=w_alloc(m,72+len);
        if(!p){release(m,list);return WSA_NOT_ENOUGH_MEMORY;}
        PUT(p+4,4,f);if(hint) PUT(p+8,8,GET(hint+8,8));
        PUT(p+16,8,len);PUT(p+32,8,p+72);PUT(p+64,8,list);
        memcpy(M(p+72,len),&sa,len);list=p;
    }
    u32 result=list?0:WSAHOST_NOT_FOUND;
    if(!over){PUT(out,8,list);return result;}
    for(int i=0;i<16;i++){
        Lookup *q=s->pending+i;
        if(q->id) continue;
        q->id=0x574100000000ull|++s->serial;q->over=over;q->out=out;q->list=list;q->result=result;
        if(handle) PUT(handle,8,q->id);
        PUT(over,8,WSA_IO_PENDING);
        q->event=event;
        if(event) PUT(event,4,0);
        return WSA_IO_PENDING;
    }
    release(m,list);return WSAENOBUFS;
}
static u64 present(Machine *m,Address *s,const char *name)
{
    char text[48];
    int legacy=IS("inet_ntoa"),wide=IS("InetNtopW");
    u64 out=A(2);
    if(legacy){
        IN_ADDR addr;
        addr.s_addr=U(0);RtlIpv4AddressToStringA(&addr,text);
        u64 *p=s->text+m->working;
        if(!*p) *p=w_alloc(m,16);
        out=*p;
    }else if(!A(1)) return failed(m,WSAEFAULT);
    else if(U(0)==2) RtlIpv4AddressToStringA((IN_ADDR *)R(A(1),4),text);
    else if(U(0)==23) RtlIpv6AddressToStringA((IN6_ADDR *)R(A(1),16),text);
    else return failed(m,WSAEAFNOSUPPORT);
    u64 n=strlen(text)+1;
    if(!out || (!legacy && A(3)<n)) return failed(m,WSAEFAULT);
    if(wide){for(u32 j=0;j<n;j++) PUT(out+2*j,2,text[j]);}
    else memcpy(M(out,n),text,n);
    return out;
}
static u64 parse(Machine *m,int wide)
{
    u64 a=A(0),out=A(3),size=A(4);
    if(U(1)!=2 && U(1)!=23){failed(m,WSAEAFNOSUPPORT);return BAD64;}
    u32 len=U(1)==2?16:28;
    if(!size || !a || !out || GET(size,4)<len){
        if(size) PUT(size,4,len);
        failed(m,WSAEFAULT);return BAD64;
    }
    SOCKADDR_INET sa={0};sa.si_family=(USHORT)U(1);
    int status;
    if(wide) status=U(1)==2?
        RtlIpv4StringToAddressExW(w_wide(m,a),1,&sa.Ipv4.sin_addr,&sa.Ipv4.sin_port):
        RtlIpv6StringToAddressExW(w_wide(m,a),&sa.Ipv6.sin6_addr,&sa.Ipv6.sin6_scope_id,&sa.Ipv6.sin6_port);
    else status=U(1)==2?
        RtlIpv4StringToAddressExA(STR(a),1,&sa.Ipv4.sin_addr,&sa.Ipv4.sin_port):
        RtlIpv6StringToAddressExA(STR(a),&sa.Ipv6.sin6_addr,&sa.Ipv6.sin6_scope_id,&sa.Ipv6.sin6_port);
    if(status){
        failed(m,WSAEINVAL);return BAD64;
    }
    memcpy(M(out,len),&sa,len);PUT(size,4,len);return 0;
}
u64 w_address_ex(Machine *m,const char *name)
{
    Address *s=extension(m,X_ADDR,sizeof *s);
    if(!s) return failed(m,8);
    u64 a=A(0),b=A(1),c=A(2);
    if(IS("GetAddrInfoExW")){
        u32 rc=lookup(m,s);if(rc) failed(m,rc);return rc;
    }
    if(IS("GetAddrInfoExCancel")){
        for(int j=0;a && j<16;j++) if(s->pending[j].id && s->pending[j].id==GET(a,8)){
            complete(m,s->pending+j,1);PUT(a,8,0);return 0;
        }
        failed(m,WSA_INVALID_HANDLE);return WSA_INVALID_HANDLE;
    }
    if(IS("FreeAddrInfoExW")){release(m,a);return 0;}
    if(IS("WSAStringToAddressW") || IS("WSAStringToAddressA")) return parse(m,IS("WSAStringToAddressW"));
    if(IS("inet_ntoa") || IS("inet_ntop") || IS("InetNtopW")) return present(m,s,name);
    if(IS("getprotobyname")){
        static const char *const names[]={"tcp","udp","icmp","ip"};
        static const u16 ids[]={6,17,1,0};
        for(int i=0;a && i<4;i++) if(!_stricmp(STR(a),names[i])){
            u64 *p=s->proto+m->working;
            if(!*p) *p=w_alloc(m,40);
            if(!*p) return failed(m,WSAENOBUFS);
            PUT(*p,8,*p+32);PUT(*p+8,8,*p+24);PUT(*p+16,2,ids[i]);
            strcpy((char *)M(*p+32,8),names[i]);return *p;
        }
        return failed(m,WSANO_DATA);
    }
    if(IS("IdnToAscii")){
        if(!b || (s32)c<-1 || !U(2) || (s32)U(4)<0 || (!A(3) && U(4))) return failed(m,87);
        int n=IdnToAscii(U(0),U(2)==UINT32_MAX?w_wide(m,b):(wchar_t *)R(b,2ull*U(2)),(int)U(2),
                         U(4)?(wchar_t *)M(A(3),2ull*U(4)):NULL,(int)U(4));
        return n?(u32)n:failed(m,GetLastError());
    }
    if(IS("DnsQuery_A")){if(!A(4) || !a) return 87;PUT(A(4),8,0);return 9852;}
    if(IS("TransmitFile")) return failed(m,WSAEOPNOTSUPP);
    if(IS("WinHttpGetProxyForUrl")) return failed(m,6); /* WinHttpOpen never issues handles. */
    if(!strncmp(name,"WinHttp",7)){
        if(!a) return failed(m,87);
        if(IS("WinHttpGetDefaultProxyConfiguration")){memset(M(a,24),0,24);PUT(a,4,1);}
        else memset(M(a,32),0,32);
        return 1;
    }
    if(IS("GetAdaptersInfo")) return b?ERROR_NO_DATA:87;
    if(IS("GetIpForwardTable") || IS("GetNetworkParams")){
        u32 n=IS("GetNetworkParams")?sizeof(FIXED_INFO):4;
        if(!b) return 87;
        u32 cap=(u32)GET(b,4);PUT(b,4,n);
        if(!a || cap<n) return n==4?ERROR_INSUFFICIENT_BUFFER:ERROR_BUFFER_OVERFLOW;
        memset(M(a,n),0,n);
        if(n>4) memcpy(M(a,4),"W64",4);
        return 0;
    }
    if(IS("if_nametoindex")) return a && !_stricmp(STR(a),"lo")?1:failed(m,ERROR_FILE_NOT_FOUND);
    if(IS("ConvertInterfaceGuidToLuid")) return a && b?ERROR_FILE_NOT_FOUND:87;
    if(IS("ConvertInterfaceLuidToIndex")){
        if(!a || !b) return 87;
        if(GET(a,8)!=0x18000001000000ull) return ERROR_FILE_NOT_FOUND;
        PUT(b,4,1);return 0;
    }
    if(IS("GetIfEntry")){
        if(!a) return 87;
        MIB_IFROW *row=(MIB_IFROW *)M(a,sizeof *row);
        if(row->dwIndex!=1) return ERROR_INVALID_DATA;
        memset(row,0,sizeof *row);row->dwIndex=1;row->dwType=24;row->dwMtu=65536;
        row->dwAdminStatus=1;row->dwOperStatus=5;memcpy(row->wszName,L"lo",6);return 0;
    }
    if(IS("IcmpCreateFile")){
        for(u32 j=0;j<32;j++) if(!(s->icmp&(1u<<j))){s->icmp|=1u<<j;return 0x57490000+j;}
        failed(m,4);return BAD64;
    }
    u32 bit=1u<<(a&31);
    if(a-0x57490000>=32 || !(s->icmp&bit)) return failed(m,6);
    if(IS("IcmpCloseHandle")){s->icmp&=~bit;return 1;}
    return failed(m,11002); /* IP_DEST_NET_UNREACHABLE */
}
