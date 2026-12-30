/* Read-only Xbox media: an extracted directory, a plain XISO, or a whole-disc image whose game
 * partition starts later. Each directory is a binary tree of entries (left and right offsets in 4-byte units, the
 * file's first sector and size, attributes, name); a lookup walks every entry of the table and compares names without
 * regard to case. Read only.
 *
 * Nearest existing: targets/xbox360_ppc/tools/xiso.py (the same file system in Python, for onboarding); the run needs
 * it in C, from the disc image the launcher hands it. */
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "xbp.h"
#include "region_guard.h"
#include "xbp_hook.h"
#include "xbp_net.h"
#include "qa_force.h"

static FILE *s_f;
static u64 s_part;
static XbpDiscEnt s_root;
static const u64 k_parts[] = {0, 0x18300000ull, 0x0FD90000ull, 0x02080000ull};

/* Extracted media use stable indices in place of XDVDFS sectors. Index each
 * directory in name order, so enumeration and saved handles survive a restart.
 * Only names from the host listing enter a path, never guest path components. */
typedef struct DiscNode {
    char *path;
    const char *name;
    u32 size, dir, first, count;
} DiscNode;
static DiscNode *nodes;
static u32 node_count, node_cap, open_node, folder_sectors;

static void close_media(void)
{
    if (s_f) fclose(s_f);
    s_f = NULL;
    for (u32 i = 0; i < node_count; ++i) free(nodes[i].path);
    free(nodes);
    nodes = NULL;
    node_cap = node_count = open_node = folder_sectors = 0;
    s_root = (XbpDiscEnt){0};
}

static int add_node(const char *parent, const char *name, u32 size, u32 dir)
{
    if (node_count == node_cap) {
        u32 cap = node_cap ? node_cap * 2u : 128u;
        if (cap >= 0x80000000u) return 0; /* high bit reserved for overrides */
        DiscNode *p = realloc(nodes, cap * sizeof *nodes);
        if (!p) return 0;
        nodes = p;
        node_cap = cap;
    }
    size_t prefix = parent ? strlen(parent) + 1 : 0;
    size_t length = prefix + strlen(name) + 1;
    char *path = malloc(length);
    if (!path) return 0;
    if (parent) {
        memcpy(path, parent, prefix - 1);
        path[prefix - 1] = '\\';
    }
    memcpy(path + prefix, name, length - prefix);
    nodes[node_count++] = (DiscNode){path, path + prefix, size, dir, 0, 0};
    folder_sectors += (u32)(((u64)size + 2047u) / 2048u);
    return 1;
}

static int by_name(const void *a, const void *b)
{
    const DiscNode *left = a, *right = b;
    int cmp = _stricmp(left->name, right->name);
    return cmp ? cmp : strcmp(left->name, right->name);
}

static int index_folder(const char *root)
{
    if (!add_node(NULL, root, 0, 1)) return 0;
    for (u32 i = 0; i < node_count; ++i) {
        if (!nodes[i].dir) continue;
        const char *path = nodes[i].path;
        size_t len = strlen(path);
        char *pattern = malloc(len + 3);
        if (!pattern) return 0;
        memcpy(pattern, path, len);
        strcpy_s(pattern + len, 3, "\\*");
        WIN32_FIND_DATAA f;
        HANDLE h = port_find_first_file(pattern, &f);
        DWORD err = GetLastError();
        free(pattern);
        if (h == INVALID_HANDLE_VALUE) {
            if (err == ERROR_FILE_NOT_FOUND) continue;
            return 0;
        }
        u32 first = node_count;
        do {
            const char *name = f.cFileName;
            if (!*name || !strcmp(name, ".") || !strcmp(name, "..") || (f.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                continue;
            u32 dir = (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            if (f.nFileSizeHigh || !add_node(path, name, dir ? 0 : f.nFileSizeLow, dir)) {
                FindClose(h);
                return 0;
            }
        } while (port_find_next_file(h, &f));
        err = GetLastError();
        FindClose(h);
        if (err != ERROR_NO_MORE_FILES) return 0;
        nodes[i].first = first;
        nodes[i].count = node_count - first;
        qsort(nodes + first, node_count - first, sizeof *nodes, by_name);
    }
    s_root = (XbpDiscEnt){0, 0, 1};
    return 1;
}

static int folder_entry(const XbpDiscEnt *d, u32 index, XbpDiscEnt *out)
{
    if (d->sector >= node_count || index >= nodes[d->sector].count) return 0;
    u32 id = nodes[d->sector].first + index;
    *out = (XbpDiscEnt){id, nodes[id].size, nodes[id].dir};
    return 1;
}

/* Bind only existing files, by their retail extent. Synthetic sectors identify
 * open handles even if the owner is removed while a read is pending. */
typedef struct DiscOverride {
    u32 owner, sector, original_size, token, size;
    const u8 *data;
    int offline;
} DiscOverride;
static DiscOverride overlays[256];
static u32 overlay_count, next_token = 0x80000000u;

static void redirect(XbpDiscEnt *e)
{
    if (e->dir) return;
    for (u32 i = 0; i < overlay_count; i++) {
        const DiscOverride *o = &overlays[i];
        if (o->sector == e->sector && o->original_size == e->size) {
            if (o->offline && xbp_net_active()) return;
            e->sector = o->token;
            e->size = o->size;
            return;
        }
    }
}

int xbp_disc_hook_add(u32 owner, const char *path, const void *bytes, u32 size)
{
    XbpDiscEnt e;
    if (!owner || !path || !bytes || !size || !next_token || overlay_count == _countof(overlays)) return 0;
    const char *ext = strrchr(path, '.');
    if (ext && !_stricmp(ext, ".xbe")) return 0;
    if (!xbp_disc_find(path, &e) || e.dir || !e.size || e.sector >= 0x80000000u) return 0;
    overlays[overlay_count++] = (DiscOverride){owner, e.sector, e.size, next_token++, size, bytes, 0};
    return 1;
}

int xbp_disc_local_add(u32 owner, const char *path, const void *bytes, u32 size)
{
    if (!xbp_disc_hook_add(owner, path, bytes, size)) return 0;
    overlays[overlay_count - 1].offline = 1;
    return 1;
}

void xbp_disc_hook_remove(u32 owner)
{
    for (u32 i = overlay_count; i--; )
        if (overlays[i].owner == owner) overlays[i] = overlays[--overlay_count];
}

static int at(u64 off, void *dst, u32 n)
{
    return s_f && !_fseeki64(s_f, (__int64)off, SEEK_SET) && fread(dst, 1, n, s_f) == n;
}

int xbp_disc_open(const char *iso)
{
    char magic[20];
    u32 v[2];
    close_media();
    DWORD attr = port_file_attributes(iso);
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
        char root[1024];
        int code = xbp_disc_root(iso, root, sizeof root);
        if (code) return code;
        if (index_folder(root)) return 0;
        close_media();
        return port_media_fail(4, "Cannot index Xbox content directory %s.", root);
    }
    s_f = port_fopen(iso, "rb");
    if (!s_f) return port_media_fail(4, "Cannot open Xbox disc %s.", iso);
    for (u32 i = 0; i < sizeof k_parts / sizeof k_parts[0]; i++) {
        if (at(k_parts[i] + 0x10000u, magic, 20) && !memcmp(magic, "MICROSOFT*XBOX*MEDIA", 20) &&
            at(k_parts[i] + 0x10014u, v, 8)) {
            s_part = k_parts[i];
            s_root.sector = v[0], s_root.size = v[1], s_root.dir = 1;
            return 0;
        }
    }
    int io = ferror(s_f);
    fclose(s_f);
    s_f = NULL;
    if (io) return port_media_fail(4, "Cannot read Xbox disc %s.", iso);
    return port_media_fail(5, "%s is not an Xbox XDVDFS image.", iso);
}

u32 xbp_disc_sectors(void)
{
    if (nodes) return folder_sectors;
    u64 end = 0;
    if (s_f && !_fseeki64(s_f, 0, SEEK_END)) end = (u64)_ftelli64(s_f);
    return end > s_part ? (u32)((end - s_part) / 2048u) : 0;
}

static int lookup(const XbpDiscEnt *d, const char *name, u32 len, XbpDiscEnt *out)
{
    if (nodes) {
        XbpDiscEnt child;
        for (u32 i = 0; folder_entry(d, i, &child); ++i) {
            const char *leaf = nodes[child.sector].name;
            if (strlen(leaf) == len && !_strnicmp(leaf, name, len)) {
                *out = child;
                return 1;
            }
        }
        return 0;
    }
    u8 *t;
    u32 todo[256], n = 0, found = 0, guard = 0;
    if (!d->dir || !d->size || d->size > 0x01000000u || (t = (u8 *)malloc(d->size)) == NULL) return 0;
    if (!at(s_part + (u64)d->sector * 2048u, t, d->size)) {
        free(t);
        return 0;
    }
    todo[n++] = 0;
    while (n && !found && guard++ < 65536u) {
        u32 o = todo[--n];
        u16 l, r;
        if (o + 14u > d->size) continue;
        memcpy(&l, t + o, 2), memcpy(&r, t + o + 2, 2);
        if (l == 0xFFFFu) continue;
        if (o + 14u + t[o + 13] <= d->size && t[o + 13] == len && !_strnicmp((const char *)t + o + 14, name, len)) {
            memcpy(&out->sector, t + o + 4, 4), memcpy(&out->size, t + o + 8, 4);
            out->dir = (t[o + 12] & 0x10u) != 0;
            found = 1;
        }
        if (l && n < 256u) todo[n++] = 4u * l;
        if (r && n < 256u) todo[n++] = 4u * r;
    }
    free(t);
    return (int)found;
}

/* The index-th entry of directory d, in the order its tree is walked (the same every run): its name and place */
int xbp_disc_entry(const XbpDiscEnt *d, u32 index, char *name, u32 cap, XbpDiscEnt *out)
{
    if (!cap) return 0;
    if (nodes) {
        if (!folder_entry(d, index, out)) return 0;
        strncpy_s(name, cap, nodes[out->sector].name, _TRUNCATE);
        redirect(out);
        return 1;
    }
    u8 *t;
    u32 todo[256], n = 0, seen = 0, guard = 0;
    int found = 0;
    if (!d->dir || !d->size || d->size > 0x01000000u || (t = (u8 *)malloc(d->size)) == NULL) return 0;
    if (!at(s_part + (u64)d->sector * 2048u, t, d->size)) {
        free(t);
        return 0;
    }
    todo[n++] = 0;
    while (n && !found && guard++ < 65536u) {
        u32 o = todo[--n];
        u16 l, r;
        if (o + 14u > d->size) continue;
        memcpy(&l, t + o, 2), memcpy(&r, t + o + 2, 2);
        if (l == 0xFFFFu) continue;
        if (r && n < 256u) todo[n++] = 4u * r;
        if (l && n < 256u) todo[n++] = 4u * l;
        if (o + 14u + t[o + 13] > d->size || seen++ != index) continue;
        u32 len = t[o + 13] < cap ? t[o + 13] : cap - 1u;
        memcpy(name, t + o + 14, len), name[len] = 0;
        memcpy(&out->sector, t + o + 4, 4), memcpy(&out->size, t + o + 8, 4);
        out->dir = (t[o + 12] & 0x10u) != 0;
        found = 1;
    }
    free(t);
    if (found) redirect(out);
    return found;
}

int xbp_disc_find(const char *path, XbpDiscEnt *e)
{
    XbpDiscEnt cur = s_root;
    char vfs[260];
    path = qa_force_vfs(path, vfs, sizeof vfs); /* --qa-vfs */
    if (!path) return 0;
    while (*path) {
        u32 len = 0;
        while (*path == '\\' || *path == '/') path++;
        while (path[len] && path[len] != '\\' && path[len] != '/') len++;
        if (!len) break;
        if (!lookup(&cur, path, len, &cur)) return 0;
        path += len;
    }
    redirect(&cur);
    *e = cur;
    return 1;
}

u32 xbp_disc_read(const XbpDiscEnt *e, u32 off, void *dst, u32 n)
{
    if (off >= e->size) return 0;
    if (n > e->size - off) n = e->size - off;
    if (e->sector >= 0x80000000u) {
        for (u32 i = 0; i < overlay_count; i++) {
            const DiscOverride *o = &overlays[i];
            if (o->token != e->sector || o->size != e->size) continue;
            memcpy(dst, o->data + off, n);
            return n;
        }
        return 0;
    }
    if (nodes) {
        if (e->sector >= node_count || nodes[e->sector].dir) return 0;
        if (!s_f || open_node != e->sector) {
            if (s_f) fclose(s_f);
            s_f = port_fopen(nodes[e->sector].path, "rb");
            open_node = e->sector;
        }
        return at(off, dst, n) ? n : 0;
    }
    return at(s_part + (u64)e->sector * 2048u + off, dst, n) ? n : 0;
}

u8 *xbp_disc_slurp(const char *path, u32 *size)
{
    XbpDiscEnt e;
    u8 *b;
    if (!xbp_disc_find(path, &e) || e.dir || (b = (u8 *)malloc(e.size ? e.size : 1u)) == NULL) return NULL;
    if (xbp_disc_read(&e, 0, b, e.size) != e.size) {
        free(b);
        return NULL;
    }
    *size = e.size;
    return b;
}
