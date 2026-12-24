/* What a bundle may hold (scene_redact.h). */
#include <ctype.h>
#include <share.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "scene_host.h"
#include "scene_redact.h"

/* Names never let in: * is any run of characters, matched against the file's name in lower case. */
static const char *const refused[] = {
    /* keys and secrets */
    "*config.local*", "*.key", "*.keys", "*retail*key*", "*cpukey*", "*kv.bin*", "*1bl*", "*smc.bin*", "*.pem", "*.pfx",
    "*.p12", "*secret*", "*token*", "*credential*", "*cookie*", "*password*", "*auth*.json", ".env*", "id_rsa*",
    "id_ed25519*",
    /* a game's disc, cartridge, programs and firmware */
    "*.iso", "*.ciso", "*.cso", "*.gcm", "*.rvz", "*.wbfs", "*.gdi", "*.cdi", "*.cue", "*.chd", "*.ccd", "*.mds", "*.mdf",
    "*.nrg", "track*.bin", "track*.raw", "*.xbe", "*.xex", "*.dol", "*.elf", "*.rel", "*.z64", "*.n64", "*.v64", "*.gba",
    "*.md", "*.gen", "*.smd", "*.rom", "*.wad", "*bios*", "*firmware*", "*.exe", "*.dll", "image.bin", "disc.bin",
    /* the machine's whole memory */
    "*.mem1", "*.mem2", "ram.bin", "mem1.bin", "mem.bin",
};

static int match(const char *pat, const char *s)
{
    for (; *pat; pat++, s++) {
        if (*pat == '*') {
            while (*pat == '*') pat++;
            if (!*pat) return 1;
            for (; *s; s++)
                if (match(pat, s)) return 1;
            return 0;
        }
        if (*pat != *s) return 0;
    }
    return !*s;
}

int scene_redact_allow_path(const char *path)
{
    char name[300];
    const char *file = path;
    size_t n;
    if (!path || !*path) return 0;
    for (const char *p = path; *p; p++)
        if (*p == '\\' || *p == '/' || *p == ':') file = p + 1; /* a colon: a second stream's name is a name too */
    n = strlen(file);
    if (!n || n >= sizeof name) return 0;
    for (size_t i = 0; i <= n; i++) name[i] = (char)tolower((unsigned char)file[i]);
    while (n && (name[n - 1] == '.' || name[n - 1] == ' ')) name[--n] = '\0'; /* Windows opens "a.iso." as "a.iso" */
    if (!strcmp(name, "phangrade-context.md")) return 1; /* text, not a Mega Drive cartridge */
    for (size_t i = 0; i < sizeof refused / sizeof refused[0]; i++)
        if (match(refused[i], name)) return 0;
    return 1;
}

typedef struct Text {
    char *p;
    size_t n, cap;
} Text;

static void add(Text *t, const char *s, size_t n)
{
    if (t->n + n + 1 > t->cap) {
        size_t cap = t->cap * 2 > t->n + n + 1 ? t->cap * 2 : t->n + n + 1024;
        char *p = (char *)realloc(t->p, cap);
        if (!p) return;
        t->p = p, t->cap = cap;
    }
    memcpy(t->p + t->n, s, n);
    t->n += n;
    t->p[t->n] = '\0';
}

/* Compared here, not with isalnum: a game that names its own isalnum links it in the C library's place. */
static int word_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || (c & 0x80);
}

/* The length at p that spells the path want, whichever slashes and case are used, a JSON string's doubled ones too. */
static size_t path_at(const char *p, const char *end, const char *want)
{
    const char *s = p;
    for (; *want; want++) {
        if (*want == '\\' || *want == '/') {
            if (s == end || (*s != '\\' && *s != '/')) return 0;
            while (s != end && (*s == '\\' || *s == '/')) s++;
        } else {
            if (s == end || tolower((unsigned char)*s) != tolower((unsigned char)*want)) return 0;
            s++;
        }
    }
    return s != end && word_char(*s) ? 0 : (size_t)(s - p);
}

static int starts(const char *p, const char *end, const char *want)
{
    size_t n = strlen(want);
    return (size_t)(end - p) >= n && !_strnicmp(p, want, n);
}

/* The length of an option or header at p whose value is a secret, up to the value; 0 if it is none. */
static size_t secret_at(const char *p, const char *end)
{
    static const char *const names[] = {"--token", "--password", "--secret", "--api-key", "--apikey", "--auth",
                                        "authorization", "password", "api_key", "apikey", "access_token", "client_secret"};
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        const char *s = p + strlen(names[i]);
        if (!starts(p, end, names[i]) || (s != end && (word_char(*s) || *s == '-'))) continue;
        const char *v = s;
        while (v != end && strchr(" \t=:\",", *v) && *v) v++;
        if (v == s || (names[i][0] != '-' && !memchr(s, '=', (size_t)(v - s)) && !memchr(s, ':', (size_t)(v - s)))) continue;
        if (starts(v, end, "bearer ") || starts(v, end, "basic ")) v = (const char *)memchr(v, ' ', (size_t)(end - v)) + 1;
        return (size_t)(v - p);
    }
    return 0;
}

static size_t value_length(const char *p, const char *end)
{
    const char *s = p;
    while (s != end && !isspace((unsigned char)*s) && !strchr("\"',}]\\", *s) && *s) s++;
    return (size_t)(s - p);
}

static size_t key_at(const char *p, const char *end) /* a key known by its own look */
{
    static const char *const heads[] = {"ghp_", "gho_", "ghs_", "github_pat_", "sk-", "xoxb-", "AKIA"};
    for (size_t i = 0; i < sizeof heads / sizeof heads[0]; i++) {
        const char *s = p + strlen(heads[i]);
        if ((size_t)(end - p) < strlen(heads[i]) || memcmp(p, heads[i], strlen(heads[i]))) continue;
        while (s != end && (word_char(*s) || *s == '-')) s++;
        if (s - p >= 20) return (size_t)(s - p);
    }
    return 0;
}

typedef struct Names {
    char home[MAX_PATH], pc[64];
} Names;

static void names_read(Names *n)
{
    wchar_t w[MAX_PATH];
    DWORD k = GetEnvironmentVariableW(L"USERPROFILE", w, MAX_PATH);
    n->home[0] = n->pc[0] = '\0';
    if (k && k < MAX_PATH) port_utf8(w, n->home, sizeof n->home);
    k = GetEnvironmentVariableW(L"COMPUTERNAME", w, MAX_PATH);
    if (k && k < MAX_PATH) port_utf8(w, n->pc, sizeof n->pc);
}

/* What stands at p, at the start of a word: *keep bytes stay and the *cut after them become the text returned; NULL: as
 * it is. */
static const char *private_at(const Names *names, const char *p, const char *end, size_t *keep, size_t *cut)
{
    *keep = 0;
    if (strlen(names->home) > 3 && (*cut = path_at(p, end, names->home)) != 0) return "<USER>";
    if (strlen(names->pc) > 2 && (*cut = path_at(p, end, names->pc)) != 0) return "<PC>";
    if ((*cut = key_at(p, end)) != 0) return "<REDACTED>";
    if ((*keep = secret_at(p, end)) != 0) return (*cut = value_length(p + *keep, end)) != 0 ? "<REDACTED>" : NULL;
    if (starts(p, end, "users\\") || starts(p, end, "users/")) { /* another user's folder, or this one's short name */
        const char *s = p + 5;
        while (s != end && (*s == '\\' || *s == '/')) s++;
        *keep = (size_t)(s - p);
        while (s != end && *s && !strchr("\\/\"'<>|:*? \r\n", *s)) s++;
        *cut = (size_t)(s - p) - *keep;
        if (*cut && !(*cut == 6 && !_strnicmp(p + *keep, "public", 6))) return "<USER>";
    }
    return NULL;
}

char *scene_redact_text(const char *text, size_t n, u32 *out_n)
{
    Names names;
    const char *end = text + n, *from = text;
    Text t = {(char *)malloc(n + 1024), 0, n + 1024};
    if (!t.p) return NULL;
    t.p[0] = '\0';
    names_read(&names);
    for (const char *p = text; p < end;) {
        size_t keep = 0, cut = 0;
        const char *to = p == text || !word_char(p[-1]) ? private_at(&names, p, end, &keep, &cut) : NULL;
        if (!to) {
            p++;
            continue;
        }
        add(&t, from, (size_t)(p + keep - from));
        add(&t, to, strlen(to));
        from = p = p + keep + cut;
    }
    add(&t, from, (size_t)(end - from));
    if (out_n) *out_n = (u32)t.n;
    return t.p;
}

static int telling(const char *line)
{
    static const char *const marks[] = {"warn", "error", "fail", "fault", "cannot", "long tick", "tick gap", "play late gap",
                                        "stop", "audio", "crash", "watchdog", "todo", "stub", "scene:"};
    char low[256];
    size_t n = 0;
    for (; line[n] && n < sizeof low - 1; n++) low[n] = (char)tolower((unsigned char)line[n]);
    low[n] = '\0';
    for (size_t i = 0; i < sizeof marks / sizeof marks[0]; i++)
        if (strstr(low, marks[i])) return 1;
    return 0;
}

char *scene_redact_log(const char *path, u32 cap, u32 *out_n, u32 *cut)
{
    char line[2048], *raw, *out = NULL;
    u32 n = 0, head = cap / 16u, tail = cap / 2u, marked = cap / 8u, kept = 0;
    long long size, at;
    FILE *f;
    Text t = {0};
    *cut = 0;
    if (!path || !*path || !scene_redact_allow_path(path) || (f = _fsopen(path, "rb", _SH_DENYNO)) == NULL) return NULL;
    if (_fseeki64(f, 0, SEEK_END) || (size = _ftelli64(f)) < 0 || _fseeki64(f, 0, SEEK_SET)) size = -1;
    if (size > (long long)cap) {
        for (at = 0; at < size - tail && fgets(line, sizeof line, f); at = _ftelli64(f)) {
            size_t k = strlen(line);
            if (at < head) add(&t, line, k);
            else if (kept < marked && telling(line)) add(&t, line, k), kept += (u32)k;
            else *cut += (u32)k;
            if (at < head && at + (long long)k >= head) {
                static const char note[] = "[... from here only lines that name a fault, a long tick or the sound ...]\n";
                add(&t, note, sizeof note - 1);
            }
        }
        sprintf_s(line, sizeof line, "[... truncated %u bytes in all; the end of the log follows ...]\n", *cut);
        add(&t, line, strlen(line));
    }
    fclose(f);
    if (size < 0) return free(t.p), NULL;
    raw = scene_read_file(path, size > (long long)cap ? tail : cap, &n);
    if (raw) add(&t, raw, n);
    free(raw);
    if (t.p) out = scene_redact_text(t.p, t.n, out_n);
    free(t.p);
    return out;
}

char *scene_redact_file(const char *path, u32 max, u32 *out_n)
{
    u32 n = 0;
    char *raw = scene_redact_allow_path(path) ? scene_read_file(path, max, &n) : NULL, *out;
    if (!raw) return NULL;
    out = scene_redact_text(raw, n, out_n);
    free(raw);
    return out;
}
