/* The lobby's worker thread: it turns the mailbox into requests, one at a time, so their order is kept and no lock
 * is held across the network. */
#include "np_lobby_internal.h"
#pragma comment(lib, "winhttp.lib")

#define g np_lobby_box

enum { BEAT_MS = 10000, CHANGE_MS = 1000, BROWSE_MS = 3000, SIGNAL_MS = 3000 };
enum { J_NONE, J_LEAVE, J_SIGNAL, J_ANNOUNCE, J_COLLECT, J_BROWSE };

typedef struct Job { NpLobbyUrl url; char path[256], body[768]; } Job; /* an empty body is a GET */

int np_lobby_crack(const char *address, NpLobbyUrl *u)
{
    wchar_t wide[512];
    URL_COMPONENTS c = {0};
    if (!address || !MultiByteToWideChar(CP_UTF8, 0, address, -1, wide, 512)) return 0;
    c.dwStructSize = sizeof c;
    c.lpszHostName = u->host, c.dwHostNameLength = 256;
    c.lpszUrlPath = u->base, c.dwUrlPathLength = 128;
    if (!WinHttpCrackUrl(wide, 0, 0, &c)) return 0;
    for (size_t n = wcslen(u->base); n && u->base[n - 1] == L'/'; n--) u->base[n - 1] = 0;
    u->port = c.nPort;
    u->secure = c.nScheme == INTERNET_SCHEME_HTTPS;
    return u->secure || (c.nScheme == INTERNET_SCHEME_HTTP &&
                         (!wcscmp(u->host, L"127.0.0.1") || !wcscmp(u->host, L"localhost")));
}

/* One request on the worker thread: the HTTP status, or 0. Redirects are refused, so a token goes nowhere else. */
static int http(HINTERNET session, const Job *j, char *reply, DWORD cap)
{
    wchar_t path[512];
    DWORD status = 0, size = sizeof status, never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER, got = 0, at = 0;
    DWORD len = (DWORD)strlen(j->body);
    *reply = 0;
    if (swprintf_s(path, 512, L"%ls%hs", j->url.base, j->path) < 0) return 0;
    HINTERNET con = WinHttpConnect(session, j->url.host, j->url.port, 0);
    HINTERNET req = con ? WinHttpOpenRequest(con, len ? L"POST" : L"GET", path, NULL, NULL, NULL,
                                             j->url.secure ? WINHTTP_FLAG_SECURE : 0) : NULL;
    if (req && WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof never) &&
        WinHttpSendRequest(req, len ? L"Content-Type: application/json" : NULL, len ? (DWORD)-1 : 0,
                           len ? (void *)j->body : NULL, len, len, 0) &&
        WinHttpReceiveResponse(req, NULL) &&
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &size, NULL)) {
        while (at + 1 < cap && WinHttpReadData(req, reply + at, cap - 1 - at, &got) && got) at += got;
        reply[at] = 0;
    }
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    return (int)status;
}

/* The Worker's objects are flat and its strings hold no quotes, so this much of a parser is enough. */
static const char *object_end(const char *p)
{
    for (int quoted = 0; *p; p++) {
        if (*p == '"') quoted = !quoted;
        else if (!quoted && *p == '}') return p;
    }
    return NULL;
}

static const char *value(const char *p, const char *end, const char *key)
{
    const char *v = strstr(p, key);
    return v && v < end ? v + strlen(key) : NULL;
}

static void field(const char *p, const char *end, const char *key, char *out, size_t cap)
{
    const char *v = value(p, end, key);
    size_t n = 0;
    for (; v && v < end && *v != '"' && n + 1 < cap; v++) out[n++] = *v >= 32 && *v < 127 ? *v : '?';
    out[n] = 0;
}

static int parse_rooms(const char *p, NpLobbyRoom *out)
{
    int n = 0;
    p = strstr(p, "\"rooms\":[");
    while (p && n < NP_LOBBY_ROOMS && (p = strchr(p, '{')) != NULL) {
        const char *end = object_end(p);
        if (!end) break;
        NpLobbyRoom r = {0};
        field(p, end, "\"room_id\":\"", r.id, sizeof r.id);
        field(p, end, "\"host_name\":\"", r.host, sizeof r.host);
        field(p, end, "\"pg_code\":\"", r.code, sizeof r.code);
        const char *used = value(p, end, "\"seats_used\":"), *seats = value(p, end, "\"seats_max\":");
        r.seats_used = used ? atoi(used) : 0;
        r.seats_max = seats ? atoi(seats) : 0;
        r.friends = value(p, end, "\"visibility\":\"friends\"") != NULL;
        if (*r.id && strlen(r.code) == NP_LOBBY_CODE - 1) out[n++] = r;
        p = end + 1;
    }
    return n;
}

static void sooner(DWORD *wait, ULONGLONG due, ULONGLONG now)
{
    DWORD left = due > now ? (DWORD)(due - now) : 0;
    if (left < *wait) *wait = left;
}

/* Lock held: the most urgent request that is due, or J_NONE and how long to sleep. */
static int next_job(Job *j, DWORD *wait)
{
    ULONGLONG now = GetTickCount64();
    *wait = INFINITE;
    j->url = g.url;
    j->body[0] = 0;
    if (!g.on) return J_NONE;
    if (*g.leaving) {
        snprintf(j->path, sizeof j->path, "/v1/leave");
        snprintf(j->body, sizeof j->body, "%s", g.leaving);
        return J_LEAVE;
    }
    if (g.tries) {
        if (now >= g.signal_due) {
            snprintf(j->path, sizeof j->path, "/v1/signal");
            snprintf(j->body, sizeof j->body, "%s", g.signal);
            return J_SIGNAL;
        }
        sooner(wait, g.signal_due, now);
    }
    if (g.hosting) {
        ULONGLONG due = g.sent + (g.dirty ? CHANGE_MS : BEAT_MS);
        if (now >= due) {
            g.dirty = 0, g.sent = now;
            snprintf(j->path, sizeof j->path, "/v1/announce");
            snprintf(j->body, sizeof j->body, "%s", g.announce);
            return J_ANNOUNCE;
        }
        sooner(wait, due, now);
        if (g.open_seats) {
            if (now >= g.collect_due) {
                g.collect_due = now + SIGNAL_MS;
                snprintf(j->path, sizeof j->path, "/v1/signal?room_id=%s&host_token=%s", g.room, g.token);
                return J_COLLECT;
            }
            sooner(wait, g.collect_due, now);
        }
    }
    if (*g.query && now - g.polled < LOBBY_IDLE_MS) {
        if (now >= g.browse_due) {
            g.browse_due = now + BROWSE_MS;
            snprintf(j->path, sizeof j->path, "%s", g.query);
            return J_BROWSE;
        }
        sooner(wait, g.browse_due, now);
    }
    return J_NONE;
}

/* Lock held. An answer for a room, code or search that has since changed is ignored. */
static void finish(int kind, const Job *j, int status, const char *reply)
{
    g.status = status;
    if (kind == J_LEAVE && !strcmp(g.leaving, j->body)) g.leaving[0] = 0;
    if (kind == J_SIGNAL && !strcmp(g.signal, j->body) && g.tries) {
        g.tries = status && status < 500 && status != 429 ? 0 : g.tries - 1;
        g.signal_due = GetTickCount64() + 1000;
    }
    if (kind == J_COLLECT && status == 200 && g.hosting && strstr(j->path, g.room)) {
        for (const char *p = strstr(reply, "PG2-"); p && g.code_count < 8; p = strstr(p + 4, "PG2-")) {
            if (strnlen(p, NP_LOBBY_CODE) < NP_LOBBY_CODE - 1) break;
            snprintf(g.codes[g.code_count++], NP_LOBBY_CODE, "%.43s", p);
        }
    }
    if (kind == J_BROWSE && !strcmp(g.query, j->path))
        g.room_count = status == 200 ? parse_rooms(reply, g.rooms) : 0;
}

DWORD WINAPI np_lobby_run(void *unused)
{
    static char reply[16384];
    static Job job;
    HINTERNET session = WinHttpOpen(L"Phangrade", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL, 0);
    (void)unused;
    if (!session) return 0;
    WinHttpSetTimeouts(session, 4000, 4000, 4000, 4000);
    for (;;) {
        DWORD wait;
        AcquireSRWLockExclusive(&np_lobby_lock);
        uint32_t began = np_lobby_epoch;
        int kind = next_job(&job, &wait);
        ReleaseSRWLockExclusive(&np_lobby_lock);
        if (kind == J_NONE) {
            WaitForSingleObject(np_lobby_wake, wait);
            continue;
        }
        int status = http(session, &job, reply, sizeof reply);
        AcquireSRWLockExclusive(&np_lobby_lock);
        if (began == np_lobby_epoch) finish(kind, &job, status, reply);
        ReleaseSRWLockExclusive(&np_lobby_lock);
    }
}
