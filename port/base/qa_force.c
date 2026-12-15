/* Level forcing for the QA sweep (qa_force.h). Guest memory is read and written one byte at a time: console_guest_ptr
 * hands a Saturn, GameCube or 360 scalar over byte-reversed and an N64 one as it lies, and a single byte is at the same
 * address on all of them. */
#include <stdlib.h>
#include <string.h>
#include "base.h"
#include "console.h"
#include "qa_force.h"

#define VFS_CAP 64
#define RAM_CAP 64
#define PATH_LEN 260
#define VAL_CAP 16
#define SEEN_CAP 4096u

typedef struct { char from[PATH_LEN], to[PATH_LEN]; int prefix; } VfsRule;
typedef struct {
    u32 addr, from, to, guard;
    u8 val[VAL_CAP], want[VAL_CAP];
    int len, guard_len, once, hit, off;
} RamRule;

static VfsRule g_vfs[VFS_CAP];
static RamRule g_ram[RAM_CAP];
static int g_vfs_n, g_ram_n;
static FILE *g_trace;
static u32 g_seen[SEEN_CAP]; /* hashes of the paths traced */
static char g_dump[PATH_LEN];
static u32 g_dump_at, g_dump_addr, g_dump_size;

/* A game's path as the rules see it: '/' between names, no device or drive, no leading '/', no ";1". */
static void plain(const char *path, char *out, size_t cap)
{
    size_t n = 0;
    if (!_strnicmp(path, "\\Device\\CdRom0", 14)) path += 14;
    else if (!strncmp(path, "\\??\\", 4)) path += 4;
    const char *colon = strchr(path, ':');
    if (colon) path = colon + 1;
    while (*path == '\\' || *path == '/') path++;
    for (; *path && *path != ';' && n + 1 < cap; path++) out[n++] = *path == '\\' ? '/' : *path;
    out[n] = 0;
}

int qa_force_tracing(void) { return g_trace != NULL; }

void qa_force_opened(const char *path)
{
    char in[PATH_LEN];
    u32 h = 2166136261u, i, k;
    if (!g_trace || !path) return;
    plain(path, in, sizeof in);
    for (const char *p = in; *p; p++) h = (h ^ (u8)(*p >= 'A' && *p <= 'Z' ? *p + 32 : *p)) * 16777619u;
    h |= 1u;
    for (i = h % SEEN_CAP, k = 0; k < SEEN_CAP; i = (i + 1u) % SEEN_CAP, k++) {
        if (g_seen[i] == h) return;
        if (!g_seen[i]) {
            g_seen[i] = h;
            break;
        }
    }
    fprintf(g_trace, "open %s\n", in);
    fflush(g_trace);
}

const char *qa_force_redirect(const char *path, char *buf, size_t cap)
{
    char in[PATH_LEN];
    if (!g_vfs_n || !path) return path;
    plain(path, in, sizeof in);
    for (int i = 0; i < g_vfs_n; i++) {
        const VfsRule *r = &g_vfs[i];
        size_t n = strlen(r->from), k = strlen(r->to);
        if (r->prefix ? _strnicmp(in, r->from, n) : _stricmp(in, r->from)) continue;
        if (!strcmp(r->to, "-")) return NULL;
        if (r->prefix && k && r->to[k - 1] == '*') snprintf(buf, cap, "%.*s%s", (int)(k - 1), r->to, in + n);
        else snprintf(buf, cap, "%s", r->to);
        return buf;
    }
    return path;
}

const char *qa_force_vfs(const char *path, char *buf, size_t cap)
{
    qa_force_opened(path);
    return qa_force_redirect(path, buf, cap);
}

static int add_vfs(const char *text)
{
    const char *eq = strchr(text, '=');
    char from[PATH_LEN];
    if (!eq || eq == text || !eq[1] || g_vfs_n == VFS_CAP || (size_t)(eq - text) >= sizeof from) return 0;
    snprintf(from, sizeof from, "%.*s", (int)(eq - text), text);
    VfsRule *r = &g_vfs[g_vfs_n++];
    plain(from, r->from, sizeof r->from);
    size_t n = strlen(r->from);
    if (n && r->from[n - 1] == '*') r->prefix = 1, r->from[n - 1] = 0;
    if (!strcmp(eq + 1, "-")) snprintf(r->to, sizeof r->to, "-");
    else plain(eq + 1, r->to, sizeof r->to);
    return r->to[0] != 0;
}

/* The bytes of bare hex digits (AABB); 0: not that. */
static int hex_bytes(const char *s, u8 *out)
{
    size_t n = strlen(s);
    if (!n || n % 2 || n / 2 > VAL_CAP || strspn(s, "0123456789abcdefABCDEF") != n) return 0;
    for (size_t i = 0; i < n / 2; i++) {
        char pair[3] = {s[2 * i], s[2 * i + 1], 0};
        out[i] = (u8)strtoul(pair, NULL, 16);
    }
    return (int)(n / 2);
}

/* The bytes of a typed value (qa_force.h); 0: not one. */
static int value_bytes(const char *s, u8 *out)
{
    static const struct { const char *tag; int size, big; } typed[] = {
        {"u8:", 1, 0}, {"u16:", 2, 0}, {"u32:", 4, 0}, {"be16:", 2, 1}, {"be32:", 4, 1}};
    int size = 0, big = 0, base = 0;
    char *end;
    if (!strncmp(s, "hex:", 4)) return hex_bytes(s + 4, out);
    if (!strncmp(s, "str:", 4)) {
        size_t n = strlen(s + 4) + 1;
        if (n > VAL_CAP) return 0;
        memcpy(out, s + 4, n);
        return (int)n;
    }
    for (int i = 0; i < (int)(sizeof typed / sizeof *typed); i++) {
        size_t t = strlen(typed[i].tag);
        if (!strncmp(s, typed[i].tag, t)) size = typed[i].size, big = typed[i].big, s += t;
        if (size) break;
    }
    if (!size) {
        size_t digits;
        if (s[0] != '0' || (s[1] | 32) != 'x') return 0;
        digits = strlen(s + 2);
        size = digits <= 2 ? 1 : digits <= 4 ? 2 : digits <= 8 ? 4 : 0;
        base = 16;
    }
    u32 v = strtoul(s, &end, base);
    if (!size || end == s || *end || (size < 4 && v >> (8 * size))) return 0;
    for (int i = 0; i < size; i++) out[i] = (u8)(v >> (8 * (big ? size - 1 - i : i)));
    return size;
}

/* GADDR:GSZ==GVAL, GVAL typed or bare hex of GSZ bytes. */
static int add_guard(RamRule *r, const char *s)
{
    char *end;
    r->guard = strtoul(s, &end, 16);
    if (end == s || *end != ':') return 0;
    u32 size = strtoul(end + 1, &end, 0);
    if (!size || size > VAL_CAP || strncmp(end, "==", 2)) return 0;
    r->guard_len = (int)size;
    return value_bytes(end + 2, r->want) == (int)size || hex_bytes(end + 2, r->want) == (int)size;
}

static int add_ram(const char *text)
{
    char s[600], *guard, *at, *end;
    if (g_ram_n == RAM_CAP || strlen(text) >= sizeof s) return 0;
    strcpy_s(s, sizeof s, text);
    RamRule *r = &g_ram[g_ram_n++];
    r->to = 0xffffffffu;
    if ((guard = strrchr(s, '?')) != NULL && strstr(guard, "==")) {
        *guard++ = 0;
        if (!add_guard(r, guard)) return 0;
    }
    if ((at = strrchr(s, '@')) != NULL) {
        *at++ = 0;
        r->from = strtoul(at, &end, 10);
        if (end == at) return 0;
        if (*end == ':') r->to = strtoul(end + 1, &end, 10);
        else r->once = 1;
        if (*end) return 0;
    }
    r->addr = strtoul(s, &end, 16);
    if (end == s || *end != '=') return 0;
    r->len = value_bytes(end + 1, r->val);
    return r->len != 0;
}

static int add_dump(const char *text)
{
    const char *at = strrchr(text, '@');
    char *end;
    if (!at || at == text || (size_t)(at - text) >= sizeof g_dump) return 0;
    snprintf(g_dump, sizeof g_dump, "%.*s", (int)(at - text), text);
    g_dump_at = strtoul(at + 1, &end, 10);
    if (*end != ':') return 0;
    g_dump_addr = strtoul(end + 1, &end, 16);
    if (*end != ':') return 0;
    g_dump_size = strtoul(end + 1, &end, 0);
    return g_dump_size && !*end;
}

/* A rule, or @FILE with one a line (blank lines and # comments skipped). */
static int add_rules(const char *text, int (*add)(const char *))
{
    char line[600];
    FILE *f;
    int ok = 1;
    if (text[0] != '@') return add(text);
    if (!(f = port_fopen(text + 1, "r"))) return 0;
    while (ok && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] && line[0] != '#') ok = add(line);
    }
    fclose(f);
    return ok;
}

int qa_force_option(const char *arg, const char *value)
{
    int ok;
    if (!value) return 0;
    if (!strcmp(arg, "--qa-vfs")) ok = add_rules(value, add_vfs);
    else if (!strcmp(arg, "--qa-ram")) ok = add_rules(value, add_ram);
    else if (!strcmp(arg, "--qa-vfs-trace")) ok = (g_trace = port_fopen(value, "w")) != NULL;
    else if (!strcmp(arg, "--qa-ram-dump")) ok = add_dump(value);
    else return 0;
    if (!ok) {
        port_log_early("qa: bad %s %s\n", arg, value);
        exit(2);
    }
    return 2;
}

/* The bytes at addr; 0: one of them is not in the game's memory (read as 0). */
static int guest_read(u32 addr, u8 *out, int n)
{
    int all = 1;
    for (int k = 0; k < n; k++) {
        const u8 *p = console_guest_ptr(addr + (u32)k, 1);
        out[k] = p ? *p : 0;
        if (!p) all = 0;
    }
    return all;
}

static void poke(RamRule *r, u32 vblank)
{
    u8 now[VAL_CAP];
    if (r->off || vblank < r->from || (r->once ? r->hit : vblank > r->to)) return;
    if (r->guard_len && (!guest_read(r->guard, now, r->guard_len) || memcmp(now, r->want, (size_t)r->guard_len))) return;
    for (int k = 0; k < r->len; k++)
        if (!console_poke(r->addr + (u32)k, r->val[k])) {
            port_log("qa: --qa-ram %x is not in the game's memory\n", r->addr + (u32)k);
            r->off = 1;
            return;
        }
    if (!r->hit) port_log("qa: --qa-ram %x, %d bytes, from vertical blank %u\n", r->addr, r->len, vblank);
    r->hit = 1;
}

static void ram_dump(void)
{
    FILE *f = port_fopen(g_dump, "wb");
    u32 missing = 0;
    if (!f) {
        port_log("qa: cannot write %s\n", g_dump);
        return;
    }
    for (u32 k = 0; k < g_dump_size; k++) {
        u8 b;
        if (!guest_read(g_dump_addr + k, &b, 1)) missing++;
        fputc(b, f);
    }
    fclose(f);
    port_log("qa: dumped %u bytes from %x to %s (%u not in memory, written as 0)\n", g_dump_size, g_dump_addr, g_dump, missing);
}

void qa_force_poll(u32 vblank)
{
    for (int i = 0; i < g_ram_n; i++) poke(&g_ram[i], vblank);
    if (g_dump_size && vblank >= g_dump_at) {
        ram_dump();
        g_dump_size = 0;
    }
}
