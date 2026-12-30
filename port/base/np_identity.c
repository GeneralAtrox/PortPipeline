#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")
#include "np_internal.h"
#include "port_addon.h"
#include "save_state.h"

static uint32_t key(const char *str)
{
    uint32_t h = 2166136261u;
    while (str && *str) h = (h ^ (uint8_t)*str++) * 16777619u;
    return h;
}

/* Preserve the historical code field and wire size for the native build.
 * Use a separate SHA-256 domain for non-default simulation identities. */
int np_code_digest(const NpConfig *cfg, uint8_t out[NET_DIGEST])
{
    static const uint8_t empty[NET_DIGEST] = {0};
    uint32_t hz = cfg->sim_hz ? cfg->sim_hz : port_sim_hz();
    const uint8_t *manifest = cfg->native_c_digest;
    if (!memcmp(manifest, empty, NET_DIGEST) && port_console.native_c_digest)
        manifest = port_console.native_c_digest;
    if (hz == port_console.tick_hz && !memcmp(manifest, empty, NET_DIGEST)) {
        memcpy(out, cfg->code_digest, NET_DIGEST);
        return 1;
    }
    uint8_t data[12 + 2 * NET_DIGEST] = "sim-hz/1";
    w32(data + 8, hz);
    memcpy(data + 12, cfg->code_digest, NET_DIGEST);
    memcpy(data + 12 + NET_DIGEST, manifest, NET_DIGEST);
    return BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, NULL, 0, data, sizeof data, out, NET_DIGEST));
}

int np_identity(NpSession *s, const NpConfig *cfg)
{
    uint8_t *b = s->identity;
    b[0] = M_IDENT;
    w32(b+1, key(port_console.id));
    w32(b+5, key(port_console.game));
    w32(b+9, save_state_this_build());
    w32(b+13, port_addons_net_mask());
    if (!np_code_digest(cfg, b+17)) return 0;
    memcpy(b+49, cfg->mod_digest, NET_DIGEST);
    b[81] = (uint8_t)s->players;
    b[82] = (uint8_t)s->isz;
    b[83] = (uint8_t)(s->portable | (!!s->g.hash << 1));
    b[84] = s->g.addon ? s->g.addon->bucket_count : 0;
    return 1;
}

int np_identical(NpSession *s, int pi, const uint8_t *b, int len)
{
    const uint8_t *a = s->identity;
    const char *why = NULL;
    char text[128];
    if (len != sizeof s->identity || *b != M_IDENT) why = "Different netplay protocol";
    else if (memcmp(a+1, b+1, 8)) why = "Different console or game";
    else if (memcmp(a+9, b+9, 4)) why = "Different executable build. Install the same version.";
    else if (memcmp(a+13, b+13, 4)) {
        snprintf(text, sizeof text, "Active add-ons differ (host %08x, guest %08x). Match enabled add-ons.",
                 r32((s->host ? a : b)+13), r32((s->host ? b : a)+13));
        why = text;
    } else if (memcmp(a+17, b+17, 32)) why = "Code or disc content differs (including simulation rate and native C)";
    else if (memcmp(a+49, b+49, 32)) why = "Mod manifests differ. Match the installed mods.";
    else if (memcmp(a+81, b+81, 4)) why = "Different seats, controls, snapshot support or multiplayer mode";
    if (!why) return 1;
    say(s, "netplay: %s", why);
    if (s->host) {
        uint8_t m[144] = {M_REFUSE};
        memcpy(m+1, why, strlen(why));
        send_msg(s, pi, 1, m, (int)strlen(why)+1);
        s->rejected++;
        event(s, NP_EV_TURNED_AWAY, 0, 0, s->last_final);
    } else {
        s->refused = 1;
        snprintf(s->diagnostic, sizeof s->diagnostic, "%s", why);
    }
    return 0;
}

const char *np_diagnostic(const NpSession *s)
{
    return *s->diagnostic ? s->diagnostic : np_end_text(s->end);
}
uint32_t np_first_tick(const NpSession *s) { return s->first; }
