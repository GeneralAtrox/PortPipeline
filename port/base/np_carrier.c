#include "np_udp_internal.h"
/* ---- the wire, through the test network when one is planted ---- */
static void raw_send(NpUdp *u, const struct sockaddr_in *to, const uint8_t *p, int len) { sendto(u->s, (const char *)p, len, 0, (const struct sockaddr *)to, sizeof *to); }

void test_tick(NpUdp *u, uint32_t now, int all)
{
    for (unsigned i = 0; u->test && i < TEST_HELD; i++)
        if (u->test[i].len && (all || (int)(now - u->test[i].due) >= 0)) raw_send(u, &u->test[i].to, u->test[i].data, u->test[i].len), u->test[i].len = 0;
}

static void carry(NpUdp *u, const struct sockaddr_in *to, const uint8_t *p, int len)
{
    if (u->blacking_out) {
        if ((int32_t)(now_ms(u)-u->blackout) < 0) { u->lost++; return; }
        u->blacking_out = 0;
    }
    if (!u->test) { raw_send(u, to, p, len); return; }
    if (rnd(100) < (uint32_t)u->loss) { u->lost++; return; }
    for (unsigned i = 0; i < TEST_HELD; i++) {
        if (u->test[i].len) continue;
        u->test[i].due = now_ms(u) + (uint32_t)u->lag + rnd((uint32_t)u->jitter + 1u);
        u->test[i].len = len, u->test[i].to = *to;
        memcpy(u->test[i].data, p, (size_t)len);
        return;
    }
    u->lost++;
}

void peer_carrier(void *ctx, const uint8_t *p, int len)
{
    UPeer *e = (UPeer *)ctx;
    if (e->bound) carry(e->u, &e->addr, p, len);
}
void door_carrier(void *ctx, const uint8_t *p, int len)
{
    Door *d = (Door *)ctx;
    carry(d->u, &d->to, p, len);
}

/* The address of the interface the default route leaves by: a UDP socket "connected" to a public address (nothing is
 * sent) is bound to it. */
int np_udp_address(char *out, int cap)
{
    WSADATA w;
    struct sockaddr_in to = {0}, me = {0};
    int len = sizeof me, ok = 0;
    SOCKET s;
    if (WSAStartup(MAKEWORD(2, 2), &w)) return 0;
    s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    to.sin_family = AF_INET, to.sin_port = htons(53);
    inet_pton(AF_INET, "8.8.8.8", &to.sin_addr);
    if (s != INVALID_SOCKET && !connect(s, (struct sockaddr *)&to, sizeof to) && !getsockname(s, (struct sockaddr *)&me, &len))
        ok = inet_ntop(AF_INET, &me.sin_addr, out, (size_t)cap) != NULL && me.sin_addr.s_addr != 0;
    if (s != INVALID_SOCKET) closesocket(s);
    WSACleanup();
    return ok;
}

double wake_us(void *self)
{
    NpUdp *u = self;
    LONG n = InterlockedCompareExchange(&u->samples, 0, 0);
    LONG64 elapsed = InterlockedCompareExchange64(&u->elapsed, 0, 0);
    return n ? (double)elapsed * 1e6 / (double)u->freq.QuadPart / n : 0.0;
}

int np_resolve(const char *addr, int port, struct sockaddr_in *out)
{
    char host[256], ps[16];
    const char *colon = strrchr(addr, ':');
    struct addrinfo hints, *res = NULL;
    if (colon) snprintf(host, sizeof host, "%.*s", (int)(colon - addr), addr), snprintf(ps, sizeof ps, "%s", colon + 1);
    else snprintf(host, sizeof host, "%s", addr), snprintf(ps, sizeof ps, "%d", port);
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host, ps, &hints, &res) || !res) {
        return -1;
    }
    memcpy(out, res->ai_addr, sizeof *out);
    freeaddrinfo(res);
    return 0;
}
