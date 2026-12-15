/* Discovery runs only for requested rooms. DNS and router control never
 * hold the carrier lock. All STUN and punch traffic uses the game socket. */
#include "np_udp_internal.h"
#include "np_nat.h"
#include <ctype.h>

static const char alphabet[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
static uint8_t checksum(const uint8_t *p)
{
    uint8_t c = 0;
    for (int i = 0; i < 20; i++) {
        c ^= p[i];
        for (int j = 0; j < 8; j++) c = (uint8_t)((c<<1) ^ ((c&128) ? 7 : 0));
    }
    return c;
}

int np_code_encode(const NpCode *c, char *out, int cap)
{
    uint8_t b[21];
    if (cap < 44 || !c->nonce || !c->lan.port || !c->lan.ip) return 0;
    memcpy(b, &c->wan.ip, 4), memcpy(b+4, &c->wan.port, 2);
    memcpy(b+6, &c->lan.ip, 4), memcpy(b+10, &c->lan.port, 2);
    memcpy(b+12, &c->nonce, 8);
    b[20] = checksum(b);
    memcpy(out, "PG2-", 4);
    int n = 4, bits = 0, digits = 0;
    unsigned x = 0;
    for (int i = 0; i <= 21; i++) {
        x = (x<<8) | (i < 21 ? b[i] : 0);
        bits += i < 21 ? 8 : 2;
        if (i == 21) x >>= 6;
        while (bits >= 5) {
            if (digits && digits%6 == 0) out[n++] = '-';
            bits -= 5;
            out[n++] = alphabet[(x>>bits)&31];
            digits++;
        }
    }
    out[n] = 0;
    return 1;
}

int np_code_decode(const char *str, NpCode *c)
{
    uint8_t b[21];
    int n = 0, bits = 0;
    unsigned x = 0;
    if (_strnicmp(str, "PG2-", 4)) return 0;
    for (str += 4; *str; str++) {
        int ch = toupper((unsigned char)*str);
        if (ch == '-' || isspace(ch)) continue;
        const char *p = strchr(alphabet, ch);
        if (!p || n >= 21) return 0;
        x = (x<<5) | (unsigned)(p-alphabet);
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            b[n++] = (uint8_t)(x >> bits);
        }
    }
    if (n != 21 || bits != 2 || (x&3) || b[20] != checksum(b)) return 0;
    memcpy(&c->wan.ip, b, 4), memcpy(&c->wan.port, b+4, 2);
    memcpy(&c->lan.ip, b+6, 4), memcpy(&c->lan.port, b+10, 2);
    memcpy(&c->nonce, b+12, 8);
    return c->nonce && c->lan.ip && c->lan.port && (!!c->wan.ip == !!c->wan.port);
}

void np_stun_request(uint8_t b[20])
{
    static const uint8_t header[8] = {0,1,0,0,0x21,0x12,0xa4,0x42};
    memcpy(b, header, 8);
    BCryptGenRandom(NULL, b+8, 12, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
}

static int be16(const uint8_t *p) { return (p[0]<<8) | p[1]; }

int np_stun_reply(const uint8_t *b, int len, const uint8_t req[20], NpAddress *out)
{
    if (len < 20 || (len&3) || be16(b) != 0x101 || be16(b+2) != len-20 || memcmp(b+4, req+4, 16)) return 0;
    NpAddress a = {0};
    for (int i = 20; i < len;) {
        int type = be16(b+i), size = be16(b+i+2);
        i += 4;
        if (size > len-i) return 0;
        if (size == 8 && b[i+1] == 1 && (type == 32 || (type == 1 && !a.ip))) {
            memcpy(&a.port, b+i+2, 2);
            memcpy(&a.ip, b+i+4, 4);
            if (type == 32) a.port ^= htons(0x2112), a.ip ^= htonl(0x2112a442);
        }
        i += (size+3)&~3;
    }
    if (!a.ip || !a.port) return 0;
    *out = a;
    return 1;
}

typedef struct Nat {
    HANDLE stop, router;
    volatile LONG refs;
    char servers[512];
    struct sockaddr_in stun[4];
    volatile LONG count, mapped;
    int hosting, attempt, server, remaining, coded;
    uint32_t probe, punch;
    uint8_t request[20];
    int (*probe_reply)(void *, int);
    NpCode self, target;
} Nat;

static void release_nat(Nat *a)
{
    if (InterlockedDecrement(&a->refs)) return;
    if (a->stop) CloseHandle(a->stop);
    free(a);
}

/* A slow system resolver must not hold up leaving a room. This worker
 * owns a Winsock reference and never touches the UDP transport. */
static DWORD WINAPI discover(void *arg)
{
    Nat *a = arg;
    WSADATA w;
    if (WSAStartup(MAKEWORD(2,2), &w)) { release_nat(a); return 0; }
    char *next = NULL;
    int n = 0;
    for (char *p = strtok_s(a->servers, " ,;", &next); p && n < 4; p = strtok_s(NULL, " ,;", &next)) {
        if (WaitForSingleObject(a->stop, 0) == WAIT_OBJECT_0) break;
        if (!np_resolve(p, 3478, &a->stun[n])) InterlockedExchange(&a->count, ++n);
    }
    WSACleanup();
    release_nat(a);
    return 0;
}

static DWORD WINAPI mapping(void *arg)
{
    Nat *a = arg;
    np_map_router(a->stop, a->self.lan.port, &a->mapped);
    return 0;
}

static int get_code(void *self, char *out, int cap)
{
    Nat *a = ((NpUdp *)self)->nat;
    if (!a->hosting && !a->coded) return 0;
    NpCode code = a->self;
    uint16_t mapped = (uint16_t)InterlockedCompareExchange(&a->mapped, 0, 0);
    if (code.wan.ip && mapped) code.wan.port = mapped;
    return np_code_encode(&code, out, cap) ? (code.wan.ip ? 2 : 1) : 0;
}

static int punch(void *self, const char *str)
{
    Nat *a = ((NpUdp *)self)->nat;
    NpCode c;
    if (!np_code_decode(str, &c) || c.nonce != a->self.nonce) return 0;
    a->target = c;
    a->remaining = 80;
    a->punch = now_ms(self);
    return 1;
}

int np_nat_open(NpUdp *u, const NpConfig *c, NpTransport *t)
{
    int coded = c && c->join && !_strnicmp(c->join, "PG2-", 4);
    if (!c || (!coded && !c->internet && !c->advertise)) return 0;
    Nat *a = u->nat = calloc(1, sizeof *a);
    if (!a) return -1;
    a->refs = 1;
    a->hosting = u->hosting;
    a->probe_reply = c->probe_reply;
    a->coded = coded;
    struct sockaddr_in local;
    int n = sizeof local;
    char ip[32];
    if (getsockname(u->s, (struct sockaddr *)&local, &n)) return -1;
    a->self.lan.port = local.sin_port;
    if ((!np_udp_address(ip, sizeof ip) && !np_preferred_address(ip, sizeof ip)) ||
        inet_pton(AF_INET, ip, &a->self.lan.ip) != 1)
        a->self.lan.ip = htonl(INADDR_LOOPBACK);
    a->probe = a->punch = now_ms(u);
    if (coded) {
        if (!np_code_decode(c->join, &a->target)) return -1;
        a->self.nonce = a->target.nonce;
    } else a->self.nonce = ((uint64_t)rnd(0)<<32) | rnd(0);
    t->join_code = get_code;
    t->punch = punch;
    if (!c->internet) return coded;
    snprintf(a->servers, sizeof a->servers, "%s", c->stun_servers ? c->stun_servers :
             "stun.l.google.com:19302,stun.cloudflare.com:3478");
    a->stop = CreateEventA(NULL, TRUE, FALSE, NULL);
    if (a->stop) {
        if (*a->servers) {
            InterlockedIncrement(&a->refs);
            HANDLE dns = CreateThread(NULL, 0, discover, a, 0, NULL);
            if (dns) CloseHandle(dns);
            else release_nat(a);
        }
        if (a->hosting) a->router = CreateThread(NULL, 0, mapping, a, 0, NULL);
    }
    return coded;
}

void np_nat_close(NpUdp *u)
{
    Nat *a = u->nat;
    if (!a) return;
    if (a->stop) SetEvent(a->stop);
    if (a->router) WaitForSingleObject(a->router, INFINITE), CloseHandle(a->router);
    release_nat(a);
}

enum { M_PUNCH = 0x50 };
static void send_punch(NpUdp *u, NpAddress addr, int answer)
{
    if (!addr.ip || !addr.port) return;
    struct sockaddr_in to = {0};
    to.sin_family = AF_INET, to.sin_addr.s_addr = addr.ip, to.sin_port = addr.port;
    uint8_t b[12] = {M_PUNCH,'G','2',(uint8_t)answer};
    memcpy(b+4, &u->nat->self.nonce, 8);
    sendto(u->s, (const char *)b, sizeof b, 0, (struct sockaddr *)&to, sizeof to);
}

void np_nat_tick(NpUdp *u, uint32_t now)
{
    Nat *a = u->nat;
    LONG n = InterlockedCompareExchange(&a->count, 0, 0);
    if (n && (int32_t)(now-a->probe) >= 0) {
        if (!a->attempt) {
            if (a->request[4] && !a->self.wan.ip) a->server = (a->server+1)%n;
            np_stun_request(a->request);
        }
        a->server %= n;
        sendto(u->s, (char *)a->request, 20, 0, (struct sockaddr *)&a->stun[a->server], sizeof a->stun[0]);
        a->probe = now + (500u<<a->attempt);
        if (++a->attempt == 3) a->attempt = 0;
    }
    if ((int32_t)(now-a->punch) < 0) return;
    if (a->hosting) {
        if (a->remaining <= 0) return;
        a->remaining--;
    } else if (!a->coded || u->peer[0].last == NET_ESTABLISHED) return;
    send_punch(u, a->target.wan, 0);
    send_punch(u, a->target.lan, 0);
    a->punch = now+200;
}

static int matches(NpAddress to, const struct sockaddr_in *from)
{
    return to.ip == from->sin_addr.s_addr && to.port == from->sin_port;
}

int np_nat_packet(NpUdp *u, const struct sockaddr_in *from, const uint8_t *b, int n)
{
    Nat *a = u->nat;
    if (n >= 20 && be16(b) == 0x101 && a->request[4] && InterlockedCompareExchange(&a->count,0,0)) {
        struct sockaddr_in *server = &a->stun[a->server];
        if (from->sin_addr.s_addr == server->sin_addr.s_addr && from->sin_port == server->sin_port &&
            np_stun_reply(b,n,a->request,&a->self.wan)) {
            a->probe = now_ms(u)+15000;
            a->attempt = 0;
        }
        return 1;
    }
    if (n > 12 && a->hosting && a->probe_reply && !memcmp(b,"PG2\x02",4)) {
        uint8_t packet[NET_MAX_MSG];
        if (n > (int)sizeof packet || memcmp(b+4,&a->self.nonce,8)) return 1;
        memcpy(packet,b,(size_t)n);
        int bytes = a->probe_reply(packet+12,n-12);
        if (bytes > 0 && bytes <= n-12) {
            packet[3] = 3;
            sendto(u->s,(const char *)packet,bytes+12,0,(const struct sockaddr *)from,sizeof *from);
        }
        return 1;
    }
    if (n != 12 || b[0] != M_PUNCH || b[1] != 'G' || b[2] != '2') return 0;
    if (memcmp(b+4, &a->self.nonce, 8)) return 1;
    NpAddress sender = {from->sin_addr.s_addr, from->sin_port};
    if (a->hosting) {
        if (!b[3]) send_punch(u, sender, 1);
    } else if (a->coded && (matches(a->target.wan, from) || matches(a->target.lan, from))) {
        if (!b[3]) send_punch(u, sender, 1);
        UPeer *e = &u->peer[0];
        if (e->last == NET_IDLE) {
            e->addr = *from;
            net_link_connect(e->link, now_ms(u));
            e->last = NET_CONNECTING;
        }
    }
    return 1;
}
