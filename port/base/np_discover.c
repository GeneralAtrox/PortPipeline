#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <bcrypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "console.h"
#include "np_discover.h"
#include "netplay.h"
#pragma comment(lib, "iphlpapi.lib")

struct NpDiscovery {
    SOCKET s;
    WSAEVENT event;
    int port, hosting;
    uint64_t nonce;
    uint32_t next;
    char self[16]; /* hosting: this computer's LAN address as np_nat.c puts it in the join code */
    NpRoom rooms[32];
};

static const char query[] = "Phangrade room v2";
static int interfaces(NpDiscovery *d, char *out, int cap)
{
    ULONG n = 16384, err = ERROR_BUFFER_OVERFLOW;
    IP_ADAPTER_ADDRESSES *list = NULL;
    int found = 0;
    for (int i = 0; i < 3 && err == ERROR_BUFFER_OVERFLOW; i++) {
        free(list);
        list = malloc(n);
        if (!list) return 0;
        err = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                                   GAA_FLAG_SKIP_DNS_SERVER, NULL, list, &n);
    }
    struct sockaddr_in to = {0};
    to.sin_family = AF_INET;
    if (d) to.sin_port = htons((u_short)(d->port+1));
    for (int vpn = 1; vpn >= 0 && !err; vpn--) {
        for (IP_ADAPTER_ADDRESSES *a = list; a; a = a->Next) {
            int radmin = (a->FriendlyName && wcsstr(a->FriendlyName, L"Radmin VPN")) ||
                         (a->Description && wcsstr(a->Description, L"Radmin VPN"));
            if (a->OperStatus != IfOperStatusUp || vpn != radmin) continue;
            for (IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u; u = u->Next) {
                struct sockaddr_in *local = (struct sockaddr_in *)u->Address.lpSockaddr;
                if (!local || local->sin_family != AF_INET) continue;
                uint32_t ip = ntohl(local->sin_addr.s_addr);
                unsigned bits = u->OnLinkPrefixLength;
                if (!vpn && (ip >> 24) != 10 && (ip >> 20) != 0xac1 && (ip >> 16) != 0xc0a8) continue;
                if (!found && out) found = inet_ntop(AF_INET, &local->sin_addr, out, (size_t)cap) != NULL;
                if (!d || !bits || bits >= 31) continue;
                to.sin_addr.s_addr = htonl(ip | (UINT32_MAX >> bits));
                sendto(d->s, query, sizeof query, 0, (struct sockaddr *)&to, sizeof to);
            }
        }
    }
    free(list);
    if (d) {
        to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        sendto(d->s, query, sizeof query, 0, (struct sockaddr *)&to, sizeof to);
    }
    return found;
}

int np_preferred_address(char *out, int cap)
{
    WSADATA w;
    if (WSAStartup(MAKEWORD(2,2), &w)) return 0;
    int found = interfaces(NULL, out, cap);
    WSACleanup();
    return found || np_udp_address(out, cap);
}

void np_discover_close(NpDiscovery *d)
{
    if (!d) return;
    if (d->s != INVALID_SOCKET) closesocket(d->s);
    if (d->event) WSACloseEvent(d->event);
    free(d);
    WSACleanup();
}

NpDiscovery *np_discover_open(int port, int hosting)
{
    WSADATA w;
    struct sockaddr_in a = {0};
    int yes = 1;
    if (port <= 0 || port >= 65535 || WSAStartup(MAKEWORD(2,2), &w)) return NULL;
    NpDiscovery *d = calloc(1, sizeof *d);
    if (!d) { WSACleanup(); return NULL; }
    d->port = port;
    d->hosting = hosting;
    if (hosting && !np_udp_address(d->self, sizeof d->self)) np_preferred_address(d->self, sizeof d->self);
    d->s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    d->event = WSACreateEvent();
    a.sin_family = AF_INET;
    a.sin_port = htons((u_short)(hosting ? port+1 : 0));
    if (d->s == INVALID_SOCKET || !d->event ||
        BCryptGenRandom(NULL, (PUCHAR)&d->nonce, sizeof d->nonce, BCRYPT_USE_SYSTEM_PREFERRED_RNG) ||
        setsockopt(d->s, SOL_SOCKET, SO_BROADCAST, (const char *)&yes, sizeof yes) ||
        bind(d->s, (struct sockaddr *)&a, sizeof a) || WSAEventSelect(d->s, d->event, FD_READ)) {
        np_discover_close(d);
        return NULL;
    }
    d->next = (uint32_t)GetTickCount64();
    return d;
}

void *np_discover_event(NpDiscovery *d) { return d ? d->event : NULL; }

int np_discover_poll(NpDiscovery *d, NpRoom *rooms, int count)
{
    uint32_t now = (uint32_t)GetTickCount64();
    WSANETWORKEVENTS ne;
    int n = 0;
    if (!d) return 0;
    WSAEnumNetworkEvents(d->s, d->event, &ne);
    if (!d->hosting && (int32_t)(now-d->next) >= 0) {
        interfaces(d, NULL, 0);
        d->next = now + 1000;
    }
    for (int i = 0; i < 32; i++)
        if (now - d->rooms[i].seen >= 4000) d->rooms[i].nonce = 0;
    for (int attempt = 0; attempt < 64; attempt++) {
        struct sockaddr_in from;
        int len = sizeof from;
        char b[sizeof query + 8 + 64] = {0};
        int size = recvfrom(d->s, b, sizeof b, 0, (struct sockaddr *)&from, &len);
        if (size < 0 && WSAGetLastError() == WSAECONNRESET) continue;
        if (size < 0) break;
        if (memcmp(b, query, sizeof query)) continue;
        if (d->hosting && size == sizeof query) {
            memcpy(b+sizeof query, &d->nonce, 8);
            snprintf(b+sizeof query+8, 64, "%.46s%c%s", port_console.game ? port_console.game : "", 0, d->self);
            sendto(d->s, b, sizeof b, 0, (struct sockaddr *)&from, len);
        } else if (!d->hosting && size == sizeof b && ntohs(from.sin_port) == d->port+1) {
            uint64_t nonce;
            NpRoom *slot = NULL;
            memcpy(&nonce, b+sizeof query, 8);
            for (int i = 0; i < 32; i++) {
                if (d->rooms[i].nonce == nonce) { slot = &d->rooms[i]; break; }
                if (!slot && !d->rooms[i].nonce) slot = &d->rooms[i];
            }
            if (!slot || !nonce) continue;
            char ip[16];
            if (!inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip)) continue;
            slot->nonce = nonce, slot->seen = now;
            snprintf(slot->game, sizeof slot->game, "%.63s", b+sizeof query+8);
            snprintf(slot->address, sizeof slot->address, "%s:%d", ip, d->port);
            const char *self = b+sizeof query+8+strnlen(slot->game, 63)+1; /* after the name; older hosts send none */
            slot->lan[0] = 0;
            int left = (int)(b+sizeof b-self);
            if (left > 0 && *self) snprintf(slot->lan, sizeof slot->lan, "%.*s:%d", left < 15 ? left : 15, self, d->port);
        }
    }
    for (int i = 0; rooms && i < 32 && n < count; i++)
        if (d->rooms[i].nonce) rooms[n++] = d->rooms[i];
    return n;
}
