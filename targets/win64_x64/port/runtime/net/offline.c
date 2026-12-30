#include "w64.h"

u64 w_net(Machine *m,const char *name)
{
    u64 b=A(1);
    if(IS("inet_addr")) return w_address(m,name);
    if(IS("send") || IS("recv") || IS("WSAConnect")) return w_sockets(m,name);
    if(IS("GetBestInterfaceEx")){
        u64 a=A(0);
        if(!w_try_ptr(m,b,4,1) || !w_try_ptr(m,a,2,0)) return 87;
        if(GET(a,2)==2 && w_try_ptr(m,a,16,0)){
            if(GET(a+4,1)!=127) return 1231;
        }else if(GET(a,2)==23 && w_try_ptr(m,a,28,0)){
            if(GET(a+8,8) || GET(a+16,8)!=(1ull<<56)) return 1231;
        }else return 87;
        PUT(b,4,1);return 0;
    }
    if(IS("WSAIoctl") || IS("WSAAddressToStringW")) return BAD64;
    if(IS("GetIpAddrTable")) return 232;
    if(!strncmp(name,"wldap32#",8)) return 0; /* No LDAP sessions. */
    if(IS("DnsQuery_UTF8") || IS("DnsQuery_W")){if(A(4)) PUT(A(4),8,0);return 9852;}
    if(IS("GetAdaptersAddresses")) return 232;
    if(IS("getaddrinfo") || IS("freeaddrinfo")) return w_address(m,name);
    if(IS("htons") || IS("ntohs")) return _byteswap_ushort((u16)A(0));
    if(IS("htonl") || IS("ntohl")) return _byteswap_ulong(U(0));
    /* Winsock itself works on a PC without a connection. */
    if(IS("WSAStartup") || IS("ws2_32#115")){
        if(b) {memset(M(b,408),0,408);PUT(b,2,0x202);PUT(b+2,2,0x202);}
        return 0;
    }
    if(IS("WSACleanup") || IS("ws2_32#116")) return 0;
    if(IS("WSAGetLastError") || IS("ws2_32#111")) return (u32)GET(m->d.scratch+48,4);
    if(IS("WSASetLastError") || IS("ws2_32#112")){PUT(m->d.scratch+48,4,U(0));return 0;}
    if(IS("curl_easy_strerror")) return w_copy(m,"offline",8);
    if(IS("curl_easy_perform") || IS("curl_easy_setopt") || IS("curl_global_init")) return 2;
    if(IS("socket") || IS("accept") || IS("connect") || IS("bind") || IS("listen") ||
       IS("sendto") || IS("recvfrom") || IS("setsockopt") || IS("getsockopt") ||
       IS("getsockname") || IS("shutdown") || IS("ioctlsocket") || IS("closesocket") ||
       IS("select")) return w_sockets(m,name);
    if(IS("WSASendTo") || IS("WSARecvFrom")) return BAD64;
    /* Ordinals stay qualified. The PE binds libcurl eagerly even when HTTP is disabled. */
    if(!strncmp(name,"libcurl-x64#",12)){
        if(IS("libcurl-x64#19")) return w_copy(m,"offline",8);
        if(IS("libcurl-x64#1") || IS("libcurl-x64#6") || IS("libcurl-x64#29")) return 0;
        return 2; /* CURLE_FAILED_INIT */
    }
    if(!strncmp(name,"ws2_32#",7)){
        switch(atoi(name+7)){
        case 8:case 14:return _byteswap_ulong(U(0));
        case 9:case 15:return _byteswap_ushort((u16)A(0));
        case 51:case 52:return 0;
        case 55:case 56: /* Offline guest has no services database. */
            PUT(m->d.scratch+48,4,11004);return 0;
        case 57:if(!A(0) || U(1)<4) return BAD64;memcpy(M(A(0),4),"W64",4);return 0;
        default:return w_sockets(m,name);
        }
    }
    if(IS("SDLNet_GetError")) return w_copy(m,"offline",8);
    if(IS("SDLNet_ResolveHost")) return BAD64;
    if(IS("SDLNet_AllocPacket") && U(0)<=65536){
        u64 a=w_alloc(m,40);PUT(a+8,8,w_alloc(m,U(0)));PUT(a+20,4,U(0));return a;
    }
    if(IS("SDLNet_UDP_Open")) return w_alloc(m,16);
    return 0;
}
