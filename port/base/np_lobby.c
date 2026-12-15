/* The lobby client's calls: each one only changes the mailbox under its lock and wakes the worker. */
#include "np_lobby_internal.h"
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")

#define g np_lobby_box

enum { RESEND_MS = 10000, SIGNAL_GAP_MS = 3000 };
enum { SLUG, NAME, TOKEN };

NpLobbyState np_lobby_box;
SRWLOCK np_lobby_lock = SRWLOCK_INIT;
HANDLE np_lobby_wake;
uint32_t np_lobby_epoch;
static HANDLE thread;

static void enter(void) { AcquireSRWLockExclusive(&np_lobby_lock); }
static void leave_lock(void) { ReleaseSRWLockExclusive(&np_lobby_lock); }

/* Only what the Worker accepts, and nothing that needs escaping in JSON or a URL. */
static void clean(char *out, size_t cap, const char *in, int kind)
{
    size_t n = 0;
    for (; in && *in && n + 1 < cap; in++) {
        char c = *in;
        int upper = c >= 'A' && c <= 'Z';
        int alnum = upper || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (kind == SLUG) out[n++] = upper ? (char)(c + 32) : alnum || c == '.' || c == '_' ? c : '-';
        else if (kind == NAME) out[n++] = c >= 32 && c < 127 && c != '"' && c != '\\' ? c : '?';
        else out[n++] = alnum || c == '-' ? c : '_';
    }
    out[n] = 0;
}

static void hex(char *out, const uint8_t *bytes, int count)
{
    for (int i = 0; i < count; i++) snprintf(out + 2 * i, 3, "%02x", bytes[i]);
}

static int random_hex(char *out, int count)
{
    uint8_t bytes[16];
    if (BCryptGenRandom(NULL, bytes, (ULONG)count, BCRYPT_USE_SYSTEM_PREFERRED_RNG)) return 0;
    hex(out, bytes, count);
    return 1;
}

static void poke(void) { if (np_lobby_wake) SetEvent(np_lobby_wake); }

int np_lobby_set_url(const char *url)
{
    NpLobbyUrl u;
    memset(&u, 0, sizeof u);
    int ok = url && *url && strlen(url) < sizeof g.address && np_lobby_crack(url, &u);
    enter();
    if (!ok || !g.on || strcmp(url, g.address)) {
        memset(&g, 0, sizeof g);
        np_lobby_epoch++;
        if (ok && !np_lobby_wake) np_lobby_wake = CreateEventW(NULL, FALSE, FALSE, NULL);
        if (ok && np_lobby_wake && !thread) thread = CreateThread(NULL, 0, np_lobby_run, NULL, 0, NULL);
        g.url = u;
        g.on = ok && thread != NULL;
        if (g.on) snprintf(g.address, sizeof g.address, "%s", url);
    }
    int on = g.on;
    leave_lock();
    poke();
    return on;
}

int np_lobby_use_default(void)
{
    char env[256];
    DWORD n = GetEnvironmentVariableA("PHANGRADE_LOBBY_URL", env, sizeof env);
    if (n == 0 || n >= sizeof env) return np_lobby_set_url(NP_LOBBY_DEFAULT_URL);
    return np_lobby_set_url(_stricmp(env, "off") ? env : "");
}

void np_lobby_announce(const char *game_id, const uint8_t mod_digest[NET_DIGEST], const char *host_name,
                       int seats_used, int seats_max, const char *pg_code, const char *group_key)
{
    char game[64], name[33], code[NP_LOBBY_CODE], key[65], digest[65], body[768];
    int changed = 0;
    if (!mod_digest || !pg_code || strlen(pg_code) != NP_LOBBY_CODE - 1) return;
    clean(game, sizeof game, game_id, SLUG);
    clean(name, sizeof name, host_name && *host_name ? host_name : "Player", NAME);
    clean(code, sizeof code, pg_code, TOKEN);
    clean(key, sizeof key, group_key, TOKEN);
    hex(digest, mod_digest, NET_DIGEST);
    enter();
    if (g.on && !g.hosting && random_hex(g.room, 8) && random_hex(g.token, 16)) {
        g.hosting = 1;
        g.sent = g.collect_due = 0;
        g.announce[0] = 0;
    }
    if (g.hosting) {
        /* a key, however short or odd, never turns into a public room */
        snprintf(body, sizeof body, "{\"room_id\":\"%s\",\"host_token\":\"%s\",\"game_id\":\"%s\",\"mod_digest\":\"%s\","
                 "\"host_name\":\"%s\",\"seats_used\":%d,\"seats_max\":%d,\"pg_code\":\"%s\",\"visibility\":\"%s\"%s%s%s}",
                 g.room, g.token, game, digest, name, seats_used, seats_max, code, *key ? "friends" : "public",
                 *key ? ",\"group_key\":\"" : "", key, *key ? "\"" : "");
        changed = strcmp(body, g.announce) != 0;
        if (changed) snprintf(g.announce, sizeof g.announce, "%s", body), g.dirty = 1;
        g.open_seats = seats_used < seats_max;
    }
    leave_lock();
    if (changed) poke();
}

void np_lobby_leave(void)
{
    enter();
    if (g.hosting)
        snprintf(g.leaving, sizeof g.leaving, "{\"room_id\":\"%s\",\"host_token\":\"%s\"}", g.room, g.token);
    g.hosting = g.code_count = 0;
    leave_lock();
    poke();
}

void np_lobby_browse_start(const char *game_id, const uint8_t mod_digest[NET_DIGEST], const char *group_key)
{
    char game[64], key[65], digest[65], query[256];
    if (!mod_digest) return;
    clean(game, sizeof game, game_id, SLUG);
    clean(key, sizeof key, group_key, TOKEN);
    hex(digest, mod_digest, NET_DIGEST);
    snprintf(query, sizeof query, "/v1/rooms?game_id=%s&mod_digest=%s%s%s", game, digest,
             *key ? "&group_key=" : "", key);
    enter();
    ULONGLONG now = GetTickCount64();
    int changed = g.on && strcmp(query, g.query);
    int paused = g.on && *g.query && now - g.polled >= LOBBY_IDLE_MS;
    if (changed) {
        snprintf(g.query, sizeof g.query, "%s", query);
        g.room_count = 0;
        g.browse_due = 0;
    }
    g.polled = now;
    leave_lock();
    if (changed || paused) poke();
}

void np_lobby_browse_stop(void)
{
    enter();
    g.query[0] = 0;
    g.room_count = 0;
    leave_lock();
}

int np_lobby_browse_poll(NpLobbyRoom *out, int cap)
{
    enter();
    ULONGLONG now = GetTickCount64();
    int paused = *g.query && now - g.polled >= LOBBY_IDLE_MS;
    int n = out && cap > 0 ? g.room_count < cap ? g.room_count : cap : 0;
    if (n) memcpy(out, g.rooms, (size_t)n * sizeof *out);
    g.polled = now;
    leave_lock();
    if (paused) poke();
    return n;
}

void np_lobby_send_signal(const char *room_id, const char *guest_code)
{
    char id[17], code[NP_LOBBY_CODE], body[128];
    if (!room_id || !guest_code || strlen(guest_code) != NP_LOBBY_CODE - 1) return;
    clean(id, sizeof id, room_id, TOKEN);
    clean(code, sizeof code, guest_code, TOKEN);
    snprintf(body, sizeof body, "{\"room_id\":\"%s\",\"guest_code\":\"%s\"}", id, code);
    enter();
    ULONGLONG now = GetTickCount64();
    int fresh = g.on && (strcmp(body, g.signal) || now - g.signalled >= RESEND_MS);
    if (fresh) {
        snprintf(g.signal, sizeof g.signal, "%s", body);
        g.tries = 3;
        g.signalled = now;
        g.signal_due = 0;
    }
    leave_lock();
    if (fresh) poke();
}

int np_lobby_poll_signal(char *out_code, size_t cap)
{
    int got = 0;
    enter();
    ULONGLONG now = GetTickCount64();
    if (out_code && cap >= NP_LOBBY_CODE && g.code_count && now - g.popped >= SIGNAL_GAP_MS) {
        memcpy(out_code, g.codes[0], NP_LOBBY_CODE);
        memmove(g.codes[0], g.codes[1], (size_t)(--g.code_count) * NP_LOBBY_CODE);
        g.popped = now;
        got = 1;
    }
    leave_lock();
    return got;
}

int np_lobby_status(void)
{
    enter();
    int status = g.status;
    leave_lock();
    return status;
}

void np_lobby_flush(uint32_t ms)
{
    ULONGLONG until = GetTickCount64() + ms;
    for (;;) {
        enter();
        int pending = g.on && g.leaving[0];
        leave_lock();
        if (!pending || GetTickCount64() >= until) return;
        Sleep(10);
    }
}
