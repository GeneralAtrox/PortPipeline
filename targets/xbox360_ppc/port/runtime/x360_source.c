/* The player's source for Xbox 360 setup (x360_setup.h): a folder of the game's files, an XDVDFS disc image, or an
 * STFS package (x360_stfs.c). Each is listed as XsEntry rows and read file by file.
 *
 * XDVDFS, from the published layout (tools/xiso.py has the same reader): the game partition sits at 0 (a bare XISO),
 * 0x18300000 (XGD1), 0xFD90000 (XGD2) or 0x2080000 (XGD3). Its volume descriptor (sector 32) starts and ends with
 * "MICROSOFT*XBOX*MEDIA" and names the root directory. A directory is a binary tree of entries: left and right child
 * offsets (16-bit, in 4-byte units, 0 none), start sector, size, attributes (0x10 a folder), name length, name. All
 * little endian; sectors are 2048 bytes from the partition's start. */
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "x360_setup.h"
#include "path_utf8.h"

#define SECTOR 2048u
#define CHUNK (4u << 20)
static const char k_magic[] = "MICROSOFT*XBOX*MEDIA";
static const u64 k_partitions[] = {0, 0x18300000ull, 0x0FD90000ull, 0x02080000ull};

static u32 le32(const u8 *p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
static u16 le16(const u8 *p) { return (u16)(p[0] | p[1] << 8); }

int xs_add(XsSource *s, const char *path, u64 where, u64 size, int dir)
{
    if (s->n == s->cap) {
        unsigned cap = s->cap ? s->cap * 2 : 1024;
        XsEntry *grown = (XsEntry *)realloc(s->e, cap * sizeof *grown);
        if (!grown) return 0;
        s->e = grown, s->cap = cap;
    }
    XsEntry *e = &s->e[s->n];
    memset(e, 0, sizeof *e);
    size_t len = strlen(path);
    if (!(e->path = (char *)malloc(len + 1))) return 0;
    memcpy(e->path, path, len + 1);
    e->where = where, e->size = size, e->dir = (u8)(dir != 0);
    s->n++;
    return 1;
}

void xs_close(XsSource *s)
{
    for (unsigned i = 0; i < s->n; i++) free(s->e[i].path);
    free(s->e);
    if (s->f) fclose(s->f);
    memset(s, 0, sizeof *s);
}

int xs_find(const XsSource *s, const char *path)
{
    for (unsigned i = 0; i < s->n; i++)
        if (!s->e[i].dir && !_stricmp(s->e[i].path, path)) return (int)i;
    return -1;
}

int xs_read_at(XsSource *s, u64 at, void *buf, size_t n)
{
    return !_fseeki64(s->f, (long long)at, SEEK_SET) && fread(buf, 1, n, s->f) == n;
}

/* ---- a folder: every file below it, by path relative to it ---- */
static int list_folder(XsSource *s, const char *rel, int depth)
{
    char pattern[1400], child[1024];
    WIN32_FIND_DATAA fd;
    if (depth > 32) return 0;
    _snprintf_s(pattern, sizeof pattern, _TRUNCATE, "%s%s%s\\*", s->root, *rel ? "\\" : "", rel);
    HANDLE h = port_find_first_file(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return depth > 0;
    int ok = 1;
    do {
        if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
        _snprintf_s(child, sizeof child, _TRUNCATE, "%s%s%s", rel, *rel ? "\\" : "", fd.cFileName);
        int dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        ok = xs_add(s, child, 0, (u64)fd.nFileSizeHigh << 32 | fd.nFileSizeLow, dir) && (!dir || list_folder(s, child, depth + 1));
    } while (ok && port_find_next_file(h, &fd));
    FindClose(h);
    return ok;
}

static int has_xex(const char *dir)
{
    char path[1100];
    _snprintf_s(path, sizeof path, _TRUNCATE, "%s\\default.xex", dir);
    DWORD a = port_file_attributes(path);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

/* The folder holding default.xex: path itself, or the one folder below it that has it (a folder with data\ in it). */
static int game_folder(const char *path, char *out, size_t cap)
{
    char pattern[1100], sub[1100];
    WIN32_FIND_DATAA fd;
    size_t n = strlen(path);
    while (n && (path[n - 1] == '\\' || path[n - 1] == '/')) n--;
    _snprintf_s(out, cap, _TRUNCATE, "%.*s", (int)n, path);
    if (has_xex(out)) return 1;
    _snprintf_s(pattern, sizeof pattern, _TRUNCATE, "%s\\*", out);
    HANDLE h = port_find_first_file(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    int found = 0;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == '.') continue;
        _snprintf_s(sub, sizeof sub, _TRUNCATE, "%s\\%s", out, fd.cFileName);
        if (has_xex(sub)) found = _snprintf_s(out, cap, _TRUNCATE, "%s", sub) > 0;
    } while (!found && port_find_next_file(h, &fd));
    FindClose(h);
    return found;
}

/* ---- an XDVDFS disc ---- */
static int list_dir(XsSource *s, u64 base, u32 sector, u32 size, const char *prefix, int depth)
{
    if (!size) return 1;
    if (depth > 32 || size > (64u << 20)) return 0;
    u8 *table = (u8 *)malloc(size);
    int *stack = (int *)malloc(sizeof(int) * (size / 4 + 1));
    u8 *seen = (u8 *)calloc(size / 4 + 1, 1);
    int ok = table && stack && seen && xs_read_at(s, base + (u64)sector * SECTOR, table, size), top = 0;
    if (ok) stack[top++] = 0;
    while (ok && top) {
        u32 off = (u32)stack[--top];
        if (seen[off / 4] || off + 14 > size) continue;
        seen[off / 4] = 1;
        u16 left = le16(table + off), right = le16(table + off + 2);
        if (left == 0xFFFF) continue; /* sector padding */
        u32 start = le32(table + off + 4), length = le32(table + off + 8);
        u8 attr = table[off + 12], len = table[off + 13];
        char path[1024];
        if (off + 14u + len > size) { ok = 0; break; }
        if (right && 4u * right < size) stack[top++] = 4 * right;
        if (left && 4u * left < size) stack[top++] = 4 * left;
        if (!len) continue;
        _snprintf_s(path, sizeof path, _TRUNCATE, "%s%s%.*s", prefix, *prefix ? "\\" : "", (int)len, (const char *)table + off + 14);
        int dir = (attr & 0x10) != 0;
        ok = xs_add(s, path, base + (u64)start * SECTOR, length, dir) && (!dir || list_dir(s, base, start, length, path, depth + 1));
    }
    free(table), free(stack), free(seen);
    return ok;
}

static int open_disc(XsSource *s)
{
    u8 vd[SECTOR];
    for (unsigned i = 0; i < sizeof k_partitions / sizeof k_partitions[0]; i++) {
        u64 base = k_partitions[i];
        if (!xs_read_at(s, base + 32u * SECTOR, vd, sizeof vd)) continue;
        if (memcmp(vd, k_magic, 20) || memcmp(vd + 0x7EC, k_magic, 20)) continue;
        s->kind = XS_DISC;
        return list_dir(s, base, le32(vd + 20), le32(vd + 24), "", 0) ? 1 : -1;
    }
    return 0;
}

int xs_open(XsSource *s, const char *path, char *why, size_t cap)
{
    u8 head[0x400];
    memset(s, 0, sizeof *s);
    DWORD a = port_file_attributes(path);
    if (a == INVALID_FILE_ATTRIBUTES) return _snprintf_s(why, cap, _TRUNCATE, "%s does not exist", path), 4;
    size_t n = strlen(path);
    if ((a & FILE_ATTRIBUTE_DIRECTORY) || (n >= 11 && !_stricmp(path + n - 11, "default.xex"))) {
        char dir[1024];
        _snprintf_s(dir, sizeof dir, _TRUNCATE, "%s", path);
        if (!(a & FILE_ATTRIBUTE_DIRECTORY)) dir[n - 11] = 0;
        if (!game_folder(*dir ? dir : ".", s->root, sizeof s->root))
            return _snprintf_s(why, cap, _TRUNCATE, "the folder %s has no default.xex", path), 4;
        s->kind = XS_FOLDER;
        if (list_folder(s, "", 0)) return 0;
        xs_close(s);
        return _snprintf_s(why, cap, _TRUNCATE, "cannot list the folder %s", path), 4;
    }
    _snprintf_s(s->root, sizeof s->root, _TRUNCATE, "%s", path);
    if (!(s->f = port_fopen(path, "rb"))) return _snprintf_s(why, cap, _TRUNCATE, "cannot open %s", path), 4;
    setvbuf(s->f, NULL, _IOFBF, 1u << 20);
    int found = 0;
    if (xs_read_at(s, 0, head, sizeof head) && (!memcmp(head, "LIVE", 4) || !memcmp(head, "PIRS", 4) || !memcmp(head, "CON ", 4)))
        found = xs_open_package(s, head, why, cap) ? 1 : -1;
    else if ((found = open_disc(s)) < 0)
        _snprintf_s(why, cap, _TRUNCATE, "the disc image %s has a damaged directory", path);
    else if (!found)
        _snprintf_s(why, cap, _TRUNCATE, "%s is not an Xbox 360 disc image, Xbox Live Arcade package or game folder", path);
    if (found > 0) return 0;
    xs_close(s);
    return 4;
}

/* ---- reading a file ---- */
int xs_stream(XsSource *s, const XsEntry *e, XsSink sink, void *ctx)
{
    if (e->dir) return 0;
    if (s->kind == XS_PACKAGE) return xs_package_stream(s, e, sink, ctx);
    u8 *buf = (u8 *)malloc(CHUNK);
    FILE *f = s->f;
    int ok = buf != NULL;
    if (ok && s->kind == XS_FOLDER) {
        char path[2048];
        _snprintf_s(path, sizeof path, _TRUNCATE, "%s\\%s", s->root, e->path);
        ok = (f = port_fopen(path, "rb")) != NULL;
    } else if (ok) ok = !_fseeki64(f, (long long)e->where, SEEK_SET);
    for (u64 left = e->size; ok && left;) {
        size_t take = left < CHUNK ? (size_t)left : CHUNK;
        ok = fread(buf, 1, take, f) == take && sink(ctx, buf, take);
        left -= take;
    }
    if (f && f != s->f) fclose(f);
    free(buf);
    return ok;
}
