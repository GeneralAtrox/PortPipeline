/* The ZIP archive (zip_write.h). */
#include <share.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "scene_redact.h"
#include "zip_write.h"

enum { LOCAL = 30, CENTRAL = 46, NAME_MAX_BYTES = 200, UTF8_NAMES = 0x0800, COPY = 65536 };

typedef struct Entry {
    char name[NAME_MAX_BYTES];
    u32 at;
    ZipEntryStat stat;
} Entry;

struct ZipWriter {
    FILE *f;
    char tmp[520];
    Entry *list;
    u32 n, cap, at, stamp;
    int failed;
};

static u8 *le(u8 *p, u32 v, int bytes)
{
    while (bytes--) *p++ = (u8)(v & 255u), v >>= 8;
    return p;
}

static void put(ZipWriter *z, const void *data, size_t n)
{
    if (z->failed || !n) return;
    if (n > 0xf0000000u - z->at || fwrite(data, 1, n, z->f) != n) z->failed = 1;
    else z->at += (u32)n;
}

static int to_archive(void *user, const u8 *data, size_t n)
{
    ZipWriter *z = (ZipWriter *)user;
    put(z, data, n);
    return !z->failed;
}

ZipWriter *zip_open(const char *tmp_path)
{
    ZipWriter *z = (ZipWriter *)calloc(1, sizeof *z);
    SYSTEMTIME t;
    if (!z) return NULL;
    if (strlen(tmp_path) >= sizeof z->tmp || (z->f = port_fopen(tmp_path, "wb")) == NULL) {
        free(z);
        return NULL;
    }
    strcpy_s(z->tmp, sizeof z->tmp, tmp_path);
    GetLocalTime(&t);
    z->stamp = (u32)(t.wYear - 1980) << 25 | (u32)t.wMonth << 21 | (u32)t.wDay << 16 | (u32)t.wHour << 11 |
               (u32)t.wMinute << 5 | (u32)t.wSecond / 2u;
    return z;
}

/* From "version needed" to the name's length: the same in both headers. */
static u8 *common(u8 *p, const ZipWriter *z, const Entry *e)
{
    p = le(p, 20, 2);
    p = le(p, UTF8_NAMES, 2);
    p = le(p, e->stat.stored ? 0u : 8u, 2);
    p = le(p, z->stamp, 4);
    p = le(p, e->stat.crc, 4);
    p = le(p, e->stat.packed, 4);
    p = le(p, e->stat.bytes, 4);
    return le(p, (u32)strlen(e->name), 2);
}

static void local(ZipWriter *z, const Entry *e)
{
    u8 h[LOCAL], *p = le(h, 0x04034b50u, 4);
    p = common(p, z, e);
    le(p, 0, 2);
    put(z, h, sizeof h);
}

/* One entry, from memory or from a file. Its header is written twice: the second time with the sizes and the sum. */
static int add(ZipWriter *z, const char *name, const u8 *data, size_t n, FILE *from, int store, ZipEntryStat *stat)
{
    size_t len = strlen(name);
    u8 *copy = NULL;
    ZipDeflate *d = NULL;
    if (z->failed || !len || len >= NAME_MAX_BYTES || n > ZIP_ENTRY_MAX || !scene_redact_allow_path(name)) return 0;
    if (z->n == z->cap) {
        u32 cap = z->cap ? z->cap * 2 : 64;
        Entry *more = cap < 65535 ? (Entry *)realloc(z->list, cap * sizeof *more) : NULL;
        if (!more) return 0;
        z->list = more, z->cap = cap;
    }
    if (from && (copy = (u8 *)malloc(COPY)) == NULL) return 0;
    if (!store && (d = zip_deflate_begin(to_archive, z)) == NULL) {
        free(copy);
        return 0;
    }
    Entry *e = &z->list[z->n];
    memset(e, 0, sizeof *e);
    strcpy_s(e->name, sizeof e->name, name);
    e->at = z->at;
    e->stat.stored = store != 0;
    local(z, e);
    put(z, name, len);
    u32 start = z->at;
    for (size_t left = n; left && !z->failed;) {
        size_t k = left;
        const u8 *p = data;
        if (from) {
            k = fread(copy, 1, left < COPY ? left : COPY, from);
            p = copy;
            if (!k) break; /* shorter than it was: what is there is the entry */
        }
        e->stat.crc = zip_crc32(e->stat.crc, p, k);
        e->stat.bytes += (u32)k;
        if (d) zip_deflate_feed(d, p, k);
        else put(z, p, k);
        left -= k;
    }
    if (d && !zip_deflate_end(d)) z->failed = 1;
    free(copy);
    e->stat.packed = z->at - start;
    if (z->failed || fseek(z->f, (long)e->at, SEEK_SET)) return z->failed = 1, 0;
    u32 end = z->at;
    local(z, e);
    z->at = end;
    if (z->failed || fseek(z->f, 0, SEEK_END)) return z->failed = 1, 0;
    z->n++;
    if (stat) *stat = e->stat;
    return 1;
}

int zip_add_mem(ZipWriter *z, const char *name, const void *data, size_t n, int store, ZipEntryStat *stat)
{
    return add(z, name, (const u8 *)data, n, NULL, store, stat);
}

int zip_add_file(ZipWriter *z, const char *name, const char *path, int store, ZipEntryStat *stat)
{
    FILE *f;
    long long n;
    if (!scene_redact_allow_path(path) || (f = port_fopen(path, "rb")) == NULL) return 0;
    int ok = !_fseeki64(f, 0, SEEK_END) && (n = _ftelli64(f)) >= 0 && n <= ZIP_ENTRY_MAX && !_fseeki64(f, 0, SEEK_SET) &&
             add(z, name, NULL, (size_t)n, f, store, stat);
    fclose(f);
    return ok;
}

u32 zip_size(const ZipWriter *z) { return z->at; }

void zip_abort(ZipWriter *z)
{
    if (!z) return;
    if (z->f) fclose(z->f);
    port_delete_file(z->tmp);
    free(z->list);
    free(z);
}

int zip_close_atomic(ZipWriter *z, const char *path)
{
    u8 h[CENTRAL] = {0}, *p;
    u32 dir = z->at, size;
    for (u32 i = 0; i < z->n; i++) {
        const Entry *e = &z->list[i];
        memset(h, 0, sizeof h);
        p = le(h, 0x02014b50u, 4);
        p = le(p, 20, 2);
        common(p, z, e);
        le(h + 42, e->at, 4);
        put(z, h, sizeof h);
        put(z, e->name, strlen(e->name));
    }
    size = z->at - dir;
    memset(h, 0, sizeof h);
    p = le(h, 0x06054b50u, 4);
    p = le(p, 0, 4);
    p = le(p, z->n, 2);
    p = le(p, z->n, 2);
    p = le(p, size, 4);
    le(p, dir, 4);
    put(z, h, 22);
    int ok = !z->failed && !ferror(z->f) && fclose(z->f) == 0;
    if (ok) {
        z->f = NULL;
        ok = port_move_file(z->tmp, path, MOVEFILE_REPLACE_EXISTING);
    }
    if (!ok) {
        zip_abort(z);
        return 0;
    }
    free(z->list);
    free(z);
    return 1;
}
