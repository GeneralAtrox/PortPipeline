/* Nearest existing: install.c (launcher errors), console_dc.c (boot digest).
 * Only the caller knows which executable is safe to run. Header text is diagnostic. */
#include <windows.h>
#include <bcrypt.h>
#include <stdarg.h>
#include <string.h>
#include "console.h"
#include "region_guard.h"
#pragma comment(lib, "bcrypt.lib")

static char s_startup_error[640];
static unsigned s_region;

unsigned port_region_index(void) { return s_region; }
void port_region_select(unsigned index) { s_region = index; }
const char *port_startup_error(void) { return *s_startup_error ? s_startup_error : NULL; }

int port_sha256_hex(const void *bytes, size_t size, char hex[65])
{
    static const char digits[] = "0123456789abcdef";
    u8 hash[32];
    hex[0] = 0;
#ifdef _WIN64
    if (size > UINT32_MAX) return 0;
#endif
    if (!BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, NULL, 0, (PUCHAR)bytes, (ULONG)size, hash, sizeof hash))) return 0;
    for (unsigned i = 0; i < sizeof hash; ++i) {
        hex[2*i] = digits[hash[i] >> 4];
        hex[2*i+1] = digits[hash[i] & 15];
    }
    hex[64] = 0;
    return 1;
}

int port_media_fail(int code, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_startup_error, sizeof s_startup_error, fmt, ap);
    va_end(ap);
    for (char *s = s_startup_error; *s; ++s)
        if (*s == '\r' || *s == '\n') *s = ' ';
    fprintf(stderr, "error: %s\n", s_startup_error);
    port_log("media: %s\n", s_startup_error);
    port_log_flush();
    return code;
}

int port_media_mismatch(const char *detected, const char *supported)
{
    return port_media_fail(PORT_EXIT_OTHER_GAME, "This image is %s, but this build of %s supports %s.",
                           detected, port_console.game, supported);
}

static u32 be(const u8 *p) { return (u32)p[0]<<24 | (u32)p[1]<<16 | (u32)p[2]<<8 | p[3]; }
static u32 le(const u8 *p) { return (u32)p[3]<<24 | (u32)p[2]<<16 | (u32)p[1]<<8 | p[0]; }

static void field(char *out, const u8 *p, size_t n)
{
    while (n && *p == ' ') ++p, --n;
    while (n && (p[n-1] == 0 || p[n-1] == ' ')) --n;
    for (size_t i = 0; i < n; ++i) out[i] = p[i] >= 32 && p[i] < 127 ? (char)p[i] : '?';
    out[n] = 0;
}

static int sega(const u8 *p, size_t n, char *out, size_t cap, const char *magic, size_t product, size_t area)
{
    char id[11], version[7], region[11];
    if (!p || n < 0x60 || memcmp(p, magic, 16)) {
        snprintf(out, cap, "an unrecognised disc");
        return 0;
    }
    field(id, p + product, 10);
    field(version, p + product + 10, 6);
    field(region, p + area, area == 0x30 ? 8 : 10);
    snprintf(out, cap, "%s%s%s (area %s)", *id ? id : "an unidentified disc", *version ? " " : "",
             version, *region ? region : "unknown");
    return 1;
}

int port_desc_dc_ip(const u8 *p, size_t n, char *out, size_t cap)
{
    return sega(p, n, out, cap, "SEGA SEGAKATANA ", 0x40, 0x30);
}

int port_desc_sat_ip(const u8 *p, size_t n, char *out, size_t cap)
{
    return sega(p, n, out, cap, "SEGA SEGASATURN ", 0x20, 0x40);
}

int port_desc_gc_hdr(const u8 *p, size_t n, char *out, size_t cap)
{
    char id[7];
    if (!p || n < 32 || be(p + 28) != 0xc2339f3du) {
        snprintf(out, cap, "an unrecognised disc");
        return 0;
    }
    field(id, p, 6);
    snprintf(out, cap, "%s revision %u (disc %u)", id, p[7], p[6]+1u);
    return 1;
}

int port_desc_xbe(const u8 *p, size_t n, char *out, size_t cap)
{
    if (p && n >= 0x11c && !memcmp(p, "XBEH", 4)) {
        u32 base = le(p + 0x104), addr = le(p + 0x118);
        if (addr >= base && addr - base <= n - 0xb0) {
            const u8 *cert = p + (addr - base);
            snprintf(out, cap, "XBE title %08X (region %08X, version %u)", le(cert+8), le(cert+0xa0), le(cert+0xac));
            return 1;
        }
    }
    snprintf(out, cap, "an unrecognised XBE");
    return 0;
}

int port_desc_xex2(const u8 *p, size_t n, char *out, size_t cap, u32 *title, u32 *media)
{
    /* Execution information is six words in the unencrypted optional header. */
    if (p && n >= 24 && !memcmp(p, "XEX2", 4)) {
        u32 end = be(p+8), count = be(p+20);
        if (end >= 24 && end <= n && count <= (end-24)/8) {
            for (u32 i = 0; i < count; ++i) {
                const u8 *h = p + 24 + i*8;
                u32 off = be(h+4);
                if (be(h) != 0x40006u || off < 24 + count*8 || off > end-24) continue;
                u32 t = be(p+off+12), m = be(p+off);
                if (title) *title = t;
                if (media) *media = m;
                snprintf(out, cap, "XEX2 title %08X, media %08X", t, m);
                return 1;
            }
        }
    }
    snprintf(out, cap, "an XEX without valid execution information");
    return 0;
}

int port_desc_n64_hdr(const u8 *p, size_t n, char *out, size_t cap)
{
    char id[5], title[21];
    if (!p || n < 64 || be(p) != 0x80371240u) {
        snprintf(out, cap, "an unrecognised cartridge");
        return 0;
    }
    field(id, p+59, 4);
    field(title, p+32, 20);
    snprintf(out, cap, "%s (%s revision %u)", *title ? title : "a cartridge", *id ? id : "unknown ID", p[63]);
    return 1;
}
