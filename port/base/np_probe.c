/* Nearest existing: np_udp.c's np_knock, which opens a link and so takes a seat for a moment, and cannot take a
 * room code. */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "np_nat.h"
#include "np_probe.h"
#pragma comment(lib, "ws2_32.lib")

/* The packets np_nat.c and np_discover.c answer */
enum { PUNCH = 0x50, PUNCH_BYTES = 12 };
static const char discover_query[] = "Phangrade room v2";
enum { DISCOVER_REPLY = sizeof discover_query + 8 + 64 };

typedef struct Ask {
    NpCode code;                  /* nonce 0: a discovery question */
    struct sockaddr_in address;
    LARGE_INTEGER sent;
    int waiting;
} Ask;
struct NpProbe {
    SOCKET s;
    LARGE_INTEGER freq;
    Ask ask[NP_PROBE_SLOTS];
};

static int parse(const char *text, struct sockaddr_in *out)
{
    char ip[64];
    const char *colon = strrchr(text, ':');
    int port = colon ? atoi(colon + 1) : 0;
    size_t n = colon ? (size_t)(colon - text) : strlen(text);
    if (!n || n >= sizeof ip) return 0;
    memcpy(ip, text, n);
    ip[n] = 0;
    memset(out, 0, sizeof *out);
    out->sin_family = AF_INET;
    out->sin_port = htons((u_short)port);
    return inet_pton(AF_INET, ip, &out->sin_addr) == 1;
}

NpProbe *np_probe_open(void)
{
    WSADATA w;
    if (WSAStartup(MAKEWORD(2, 2), &w)) return NULL;
    NpProbe *p = calloc(1, sizeof *p);
    u_long nonblocking = 1;
    if (p) p->s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (!p || p->s == INVALID_SOCKET || ioctlsocket(p->s, FIONBIO, &nonblocking)) {
        if (p && p->s != INVALID_SOCKET) closesocket(p->s);
        free(p);
        WSACleanup();
        return NULL;
    }
    QueryPerformanceFrequency(&p->freq);
    return p;
}

void np_probe_close(NpProbe *p)
{
    if (!p) return;
    closesocket(p->s);
    free(p);
    WSACleanup();
}

static void punch(NpProbe *p, NpAddress to, uint64_t nonce)
{
    if (!to.ip || !to.port) return;
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET, a.sin_addr.s_addr = to.ip, a.sin_port = to.port;
    uint8_t b[PUNCH_BYTES] = {PUNCH, 'G', '2', 0};
    memcpy(b + 4, &nonce, 8);
    sendto(p->s, (const char *)b, sizeof b, 0, (struct sockaddr *)&a, sizeof a);
}

void np_probe_send(NpProbe *p, int slot, const char *to)
{
    if (!p || !to || slot < 0 || slot >= NP_PROBE_SLOTS) return;
    Ask *a = &p->ask[slot];
    memset(a, 0, sizeof *a);
    QueryPerformanceCounter(&a->sent);
    if (np_code_decode(to, &a->code)) {
        punch(p, a->code.wan, a->code.nonce);
        punch(p, a->code.lan, a->code.nonce);
        a->waiting = 1;
        return;
    }
    a->code.nonce = 0;
    if (!parse(to, &a->address) || !a->address.sin_port) return;
    struct sockaddr_in query = a->address;
    query.sin_port = htons((u_short)(ntohs(a->address.sin_port) + 1));
    a->address = query;
    sendto(p->s, discover_query, sizeof discover_query, 0, (struct sockaddr *)&query, sizeof query);
    a->waiting = 1;
}

void np_probe_poll(NpProbe *p, int *ms, int count)
{
    for (int i = 0; p && i < 64; i++) {
        struct sockaddr_in from;
        int len = sizeof from;
        char b[DISCOVER_REPLY] = {0};
        int size = recvfrom(p->s, b, sizeof b, 0, (struct sockaddr *)&from, &len);
        if (size < 0 && WSAGetLastError() == WSAECONNRESET) continue;
        if (size < 0) break;
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        for (int slot = 0; slot < NP_PROBE_SLOTS && slot < count; slot++) {
            Ask *a = &p->ask[slot];
            if (!a->waiting) continue;
            int hit = a->code.nonce
                          ? size == PUNCH_BYTES && (uint8_t)b[0] == PUNCH && b[1] == 'G' && b[2] == '2' && b[3] == 1 &&
                                !memcmp(b + 4, &a->code.nonce, 8)
                          : size == DISCOVER_REPLY && !memcmp(b, discover_query, sizeof discover_query) &&
                                from.sin_addr.s_addr == a->address.sin_addr.s_addr && from.sin_port == a->address.sin_port;
            if (!hit) continue;
            a->waiting = 0;
            ms[slot] = (int)((now.QuadPart - a->sent.QuadPart) * 1000 / p->freq.QuadPart);
        }
    }
}

int np_probe_local(const char *address)
{
    struct sockaddr_in a;
    WSADATA w;
    if (!address || WSAStartup(MAKEWORD(2, 2), &w)) return 0;
    int local = 0;
    if (parse(address, &a)) {
        SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        a.sin_port = 0; /* only a local address can be bound */
        if (s != INVALID_SOCKET) {
            local = bind(s, (struct sockaddr *)&a, sizeof a) == 0;
            closesocket(s);
        }
    }
    WSACleanup();
    return local;
}
