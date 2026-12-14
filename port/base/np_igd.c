/* Router control is confined to the IPv4 default gateway and runs off the
 * game and transport threads. Prefer a renewable NAT-PMP lease, then IGD. */
#include "np_udp_internal.h"
#include "np_nat.h"
#include <iphlpapi.h>
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "iphlpapi.lib")

typedef struct Router {
    struct sockaddr_in gateway;
    char ip[16], local[16], service[96], path[512];
    INTERNET_PORT http;
    uint16_t port, external;
    HANDLE stop;
} Router;

void np_pmp_request(uint8_t b[12], uint16_t local, uint16_t external, uint32_t seconds)
{
    uint32_t lease = htonl(seconds);
    memset(b, 0, 12);
    b[1] = 1;
    memcpy(b+4, &local, 2);
    if (seconds) memcpy(b+6, &external, 2);
    memcpy(b+8, &lease, 4);
}

int np_pmp_reply(const uint8_t *b, int n, uint16_t local, uint16_t *external)
{
    if (n != 16 || b[0] || b[1] != 129 || b[2] || b[3] || memcmp(b+8,&local,2) ||
        !(b[10]|b[11]) || !(b[12]|b[13]|b[14]|b[15])) return 0;
    memcpy(external, b+10, 2);
    return 1;
}

static SOCKET datagram(DWORD timeout)
{
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s != INVALID_SOCKET && setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char *)&timeout, sizeof timeout)) {
        closesocket(s);
        return INVALID_SOCKET;
    }
    return s;
}

static int pmp(Router *r, int add)
{
    SOCKET s = datagram(350);
    if (s == INVALID_SOCKET) return 0;
    uint8_t msg[12], reply[32];
    np_pmp_request(msg, r->port, r->external, add ? 600 : 0);
    int ok = 0;
    if (!connect(s,(struct sockaddr *)&r->gateway,sizeof r->gateway)) {
        for (int i = 0; i < 2 && !ok; i++) {
            if (send(s,(char *)msg,sizeof msg,0) != sizeof msg || !add) break;
            int n = recv(s,(char *)reply,sizeof reply,0);
            ok = np_pmp_reply(reply,n,r->port,&r->external);
            if (WaitForSingleObject(r->stop,0) == WAIT_OBJECT_0) break;
        }
    }
    closesocket(s);
    return ok;
}

static int field(const char *xml, const char *tag, char *out, size_t cap)
{
    const char *a = strstr(xml,tag);
    if (!a) return 0;
    a += strlen(tag);
    const char *b = strpbrk(a,"<\r\n");
    if (!b || b == a || (size_t)(b-a) >= cap) return 0;
    memcpy(out,a,(size_t)(b-a));
    out[b-a] = 0;
    return 1;
}

int np_igd_service(const char *xml, char *service, char *path)
{
    static const char *const services[] = {
        "urn:schemas-upnp-org:service:WANIPConnection:2",
        "urn:schemas-upnp-org:service:WANIPConnection:1",
        "urn:schemas-upnp-org:service:WANPPPConnection:1"
    };
    for (int i = 0; i < 3; i++) {
        const char *s = strstr(xml, services[i]);
        if (!s) continue;
        const char *end = strstr(s,"</service>"), *url = strstr(s,"<controlURL>");
        if (!end || !url || url >= end || !field(url,"<controlURL>",path,512)) continue;
        strcpy_s(service,96,services[i]);
        return 1;
    }
    return 0;
}

int np_igd_action(char *buf, int cap, const char *service, const char *local, unsigned port, int add)
{
    const char *action = add ? "AddPortMapping" : "DeletePortMapping";
    char args[384] = {0};
    if (add) snprintf(args, sizeof args,
        "<NewInternalPort>%u</NewInternalPort><NewInternalClient>%s</NewInternalClient>"
        "<NewEnabled>1</NewEnabled><NewPortMappingDescription>Phangrade</NewPortMappingDescription>"
        "<NewLeaseDuration>600</NewLeaseDuration>", port, local);
    int n = snprintf(buf,(size_t)cap,
        "<?xml version=\"1.0\"?><s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
        "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:%s xmlns:u=\"%s\">"
        "<NewRemoteHost></NewRemoteHost><NewExternalPort>%u</NewExternalPort>"
        "<NewProtocol>UDP</NewProtocol>%s</u:%s></s:Body></s:Envelope>", action,service,port,args,action);
    return n > 0 && n < cap ? n : 0;
}

/* Do not follow redirects or accept a control endpoint off the gateway. */
static int location(Router *r, const char *url)
{
    if (_strnicmp(url,"http://",7)) return 0;
    const char *host = url+7;
    if (strncmp(host,r->ip,strlen(r->ip))) return 0;
    const char *p = host+strlen(r->ip);
    unsigned long port = 80;
    if (*p == ':') {
        char *end;
        port = strtoul(p+1,&end,10);
        p = end;
    }
    if (*p != '/' || !port || port > 65535 || strlen(p) >= sizeof r->path) return 0;
    r->http = (INTERNET_PORT)port;
    strcpy_s(r->path,sizeof r->path,p);
    return 1;
}

static int ssdp(Router *r)
{
    static const char search[] = "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\n"
        "MAN: \"ssdp:discover\"\r\nMX: 1\r\nST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n\r\n";
    SOCKET s = datagram(250);
    if (s == INVALID_SOCKET) return 0;
    struct sockaddr_in to = {0}, from;
    to.sin_family = AF_INET, to.sin_port = htons(1900);
    inet_pton(AF_INET,"239.255.255.250",&to.sin_addr);
    sendto(s,search,sizeof search-1,0,(struct sockaddr *)&to,sizeof to);
    int ok = 0;
    for (int i = 0; i < 6 && WaitForSingleObject(r->stop,0) == WAIT_TIMEOUT && !ok; i++) {
        char reply[2048];
        int len = sizeof from;
        int n = recvfrom(s,reply,sizeof reply-1,0,(struct sockaddr *)&from,&len);
        if (n <= 0 || from.sin_addr.s_addr != r->gateway.sin_addr.s_addr) continue;
        reply[n] = 0;
        char *next = NULL;
        for (char *p = strtok_s(reply,"\r\n",&next); p; p = strtok_s(NULL,"\r\n",&next))
            if (!_strnicmp(p,"Location:",9)) { ok = location(r,p+9+strspn(p+9," \t")); break; }
    }
    closesocket(s);
    return ok;
}

static int http(Router *r, char *description, int add)
{
    wchar_t host[16], path[512], headers[320] = {0};
    char body[1024];
    DWORD n = 0, status = 0, size = sizeof status, redirects = WINHTTP_DISABLE_REDIRECTS;
    if (!MultiByteToWideChar(CP_UTF8,0,r->ip,-1,host,16) ||
        !MultiByteToWideChar(CP_UTF8,0,r->path,-1,path,512)) return 0;
    if (!description) {
        n = (DWORD)np_igd_action(body,sizeof body,r->service,r->local,ntohs(r->port),add);
        if (!n) return 0;
        swprintf_s(headers,320,L"Content-Type: text/xml; charset=\"utf-8\"\r\nSOAPAction: \"%hs#%lsPortMapping\"\r\n",
                   r->service,add ? L"Add" : L"Delete");
    }
    HINTERNET session = WinHttpOpen(L"Phangrade",WINHTTP_ACCESS_TYPE_NO_PROXY,NULL,NULL,0);
    if (!session) return 0;
    WinHttpSetTimeouts(session,700,700,700,700);
    HINTERNET con = WinHttpConnect(session,host,r->http,0);
    HINTERNET req = con ? WinHttpOpenRequest(con,description ? L"GET" : L"POST",path,NULL,NULL,NULL,0) : NULL;
    int ok = req && WinHttpSetOption(req,WINHTTP_OPTION_DISABLE_FEATURE,&redirects,sizeof redirects) &&
        WinHttpSendRequest(req,headers,(DWORD)-1,n ? body : NULL,n,n,0) && WinHttpReceiveResponse(req,NULL) &&
        WinHttpQueryHeaders(req,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,NULL,&status,&size,NULL) && status == 200;
    if (ok && description) {
        DWORD at = 0, got;
        while (at < 65535 && WaitForSingleObject(r->stop,0) == WAIT_TIMEOUT &&
               WinHttpReadData(req,description+at,65535-at,&got) && got) at += got;
        description[at] = 0;
    }
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    WinHttpCloseHandle(session);
    return ok;
}

static int igd(Router *r)
{
    char xml[65536], control[512];
    if (!ssdp(r) || !http(r,xml,0) || !np_igd_service(xml,r->service,control)) return 0;
    if (control[0] == '/') strcpy_s(r->path,sizeof r->path,control);
    else if (strstr(control,"://")) {
        if (!location(r,control)) return 0;
    } else {
        char *last = strrchr(r->path,'/');
        if (!last || last-r->path+strlen(control)+1 >= sizeof r->path) return 0;
        strcpy_s(last+1,sizeof r->path-(size_t)(last+1-r->path),control);
    }
    return http(r,NULL,1);
}

void np_map_router(HANDLE stop, uint16_t port, volatile LONG *external)
{
    MIB_IPFORWARDROW route;
    Router r = {0};
    if (GetBestRoute(htonl(0x08080808),0,&route) || !route.dwForwardNextHop ||
        !np_udp_address(r.local,sizeof r.local)) return;
    r.port = r.external = port;
    r.stop = stop;
    r.gateway.sin_family = AF_INET;
    r.gateway.sin_addr.s_addr = route.dwForwardNextHop;
    r.gateway.sin_port = htons(5351);
    if (!inet_ntop(AF_INET,&r.gateway.sin_addr,r.ip,sizeof r.ip)) return;
    int mapped = pmp(&r,1);
    if (!mapped && (WaitForSingleObject(stop,0) != WAIT_TIMEOUT || !igd(&r))) return;
    do {
        InterlockedExchange(external,mapped ? r.external : port);
        if (WaitForSingleObject(stop,240000) != WAIT_TIMEOUT) break;
    } while (mapped ? pmp(&r,1) : http(&r,NULL,1));
    InterlockedExchange(external,0);
    if (mapped) pmp(&r,0);
    else http(&r,NULL,0);
}
