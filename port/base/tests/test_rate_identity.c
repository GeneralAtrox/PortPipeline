/* Link np_identity.c and np_match.c with /Gy /link /OPT:REF. */
#include <assert.h>
#include "np_internal.h"
#include "np_match.h"
#include "port_addon.h"
#include "save_state.h"
#include "np_lobby.h"
#include "np_discover.h"
#include "np_nat.h"

/* Exercise the real discovery digest and handshake without opening sockets. */
void say(NpSession *s, const char *fmt, ...) { (void)s; (void)fmt; }
void event(NpSession *s, NpEventKind k, int a, int b, u32 t) { (void)s; (void)k; (void)a; (void)b; (void)t; }
void send_msg(NpSession *s, int p, int r, const void *data, int n) { (void)s; (void)p; (void)r; (void)data; (void)n; }
const char *np_end_text(NpEnd e) { (void)e; return ""; }
int np_lobby_use_default(void) { return 0; }
void np_lobby_leave(void) {}
void np_lobby_browse_stop(void) {}
int np_lobby_status(void) { return 0; }
int np_lobby_browse_poll(NpLobbyRoom *r, int n) { (void)r; (void)n; return 0; }
int np_lobby_poll_signal(char *code, size_t cap) { (void)code; (void)cap; return 0; }
void np_lobby_send_signal(const char *id, const char *code) { (void)id; (void)code; }
void np_lobby_browse_start(const char *id, const u8 *d, const char *key) { (void)id; (void)d; (void)key; }
void np_lobby_announce(const char *id, const u8 *d, const char *name, int used, int max, const char *code, const char *key)
{
    (void)id; (void)d; (void)name; (void)used; (void)max; (void)code; (void)key;
}
NpDiscovery *np_discover_open(int port, int hosting) { (void)port; (void)hosting; return NULL; }
int np_discover_poll(NpDiscovery *d, NpRoom *r, int n) { (void)d; (void)r; (void)n; return 0; }
void np_discover_close(NpDiscovery *d) { (void)d; }
int np_code_decode(const char *code, NpCode *c) { (void)code; (void)c; return 0; }

static u8 manifest[NET_DIGEST];
const PortConsole port_console = {.id = "test", .game = "test", .tick_hz = 60, .native_c_digest = manifest};
u32 save_state_this_build(void) { return 1; }
u32 port_addons_net_mask(void) { return 0; }

int main(void)
{
    /* SHA-256 of the old all-zero 64/96 byte records. */
    static const u8 historical[2][NET_DIGEST] = {
        {245, 165, 253, 66, 209, 106, 32, 48, 39, 152, 239, 110, 211, 9, 151, 155, 67, 0, 61, 35, 32, 217, 240, 232, 234, 152, 49, 169, 39, 89, 251, 75},
        {46, 169, 171, 145, 152, 209, 99, 128, 7, 64, 12, 210, 195, 190, 241, 204, 116, 91, 134, 75, 118, 1, 26, 14, 27, 197, 33, 128, 172, 100, 82, 212},
    };
    static NpSession s;
    NpConfig cfg = {0};
    u8 room[NET_DIGEST], rate[NET_DIGEST], code[NET_DIGEST];
    for (int mods = 0; mods <= 1; ++mods) {
        cfg = (NpConfig){0};
        port_rates = (PortRates){0};
        assert(np_identity(&s, &cfg));
        assert(!memcmp(s.identity + 17, cfg.code_digest, NET_DIGEST));
        np_match_digest(&cfg, mods, room);
        assert(!memcmp(room, historical[mods], NET_DIGEST));
        u8 original[sizeof s.identity];
        memcpy(original, s.identity, sizeof original);
        assert(np_identical(&s, 0, original, sizeof original));
        cfg.sim_hz = 60;
        np_match_digest(&cfg, mods, rate);
        assert(!memcmp(room, rate, NET_DIGEST));
        cfg.sim_hz = 144;
        np_match_digest(&cfg, mods, rate);
        assert(memcmp(room, rate, NET_DIGEST));
        assert(np_identity(&s, &cfg));
        assert(!np_identical(&s, 0, original, sizeof original));
        memcpy(code, s.identity + 17, NET_DIGEST);
        assert(memcmp(code, cfg.code_digest, NET_DIGEST));
        cfg.sim_hz = 0;
        port_rates.sim_hz = 144;
        for (unsigned i = 0; i < 3; ++i) {
            port_rates.present_hz = (unsigned[]){60, 120, 144}[i];
            np_match_digest(&cfg, mods, room);
            assert(!memcmp(room, rate, NET_DIGEST));
            assert(np_identity(&s, &cfg));
            assert(!memcmp(code, s.identity + 17, NET_DIGEST));
        }
        cfg.native_c_digest[31] = 1;
        np_match_digest(&cfg, mods, room);
        assert(memcmp(room, rate, NET_DIGEST));
        assert(np_identity(&s, &cfg));
        assert(memcmp(code, s.identity + 17, NET_DIGEST));
        cfg.native_c_digest[31] = 0;
        manifest[31] = 1;
        np_match_digest(&cfg, mods, rate);
        assert(!memcmp(room, rate, NET_DIGEST));
        port_rates.sim_hz = 0;
        np_match_digest(&cfg, mods, rate);
        assert(memcmp(room, rate, NET_DIGEST) && memcmp(rate, historical[mods], NET_DIGEST));
        manifest[31] = 0;
    }
    puts("PASS historical SHA-256, rate and manifest isolation, cross-presentation matching");
}
