/* An STFS package (Xbox Live Arcade titles: magic LIVE, PIRS or CON) as a setup source (x360_setup.h). From the
 * published STFS layout; tools/stfs.py is the same reader in Python.
 *
 * The header's volume descriptor (at 0x379) holds the block separation byte (bit 0 clear: two hash blocks between
 * runs, set: one), the file table's block count (16-bit) and first block (24-bit), both little endian. Data is in
 * 4 KB blocks from the header size rounded up to 4 KB; after every 0xAA data blocks comes a hash block (0x18 bytes a
 * block: a 20-byte hash, a status byte and the 24-bit big-endian number of the file's next block), a level-1 block
 * after every 0x70E4. The file table is 0x40-byte entries: name (0x28), flags (bits 0-5 the name's length, bit 6 the
 * blocks are consecutive, bit 7 a folder), block count (24-bit LE at 0x29), first block (24-bit LE at 0x2F), parent
 * entry (16-bit BE at 0x32, -1 the root) and size (32-bit BE at 0x34). */
#include <stdlib.h>
#include <string.h>
#include "x360_setup.h"

#define BLOCK 0x1000u
#define PER_HASH 0xAAu
#define PER_L1 0x70E4u
#define RUN 256u /* blocks read at once */

static u32 be32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static u32 le24(const u8 *p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16; }

/* The backing block of data block n (hash blocks counted). */
static u64 data_block(const XsSource *s, u64 n)
{
    int sex = s->sex;
    u64 r = (((n + PER_HASH) / PER_HASH) << sex) + n;
    if (n < PER_HASH) return r;
    if (n < PER_L1) return r + (((n + PER_L1) / PER_L1) << sex);
    return (1ull << sex) + r + (((n + PER_L1) / PER_L1) << sex);
}

/* The backing block of the hash block holding data block n's entry, its active copy. */
static u64 hash_block(const XsSource *s, u64 n)
{
    int sex = s->sex;
    u64 r = 0;
    if (n >= PER_HASH) {
        r = (n / PER_HASH) * ((1ull << sex) + PER_HASH) + (((n / PER_L1) + 1) << sex);
        if (n / PER_L1) r += 1ull << sex;
    }
    return r + (sex && s->allocated <= PER_HASH ? (u64)((s->separation >> 1) & 1) : 0);
}

static int next_block(XsSource *s, u32 n, u32 *next)
{
    u8 b[3];
    if (!xs_read_at(s, s->first + (hash_block(s, n) << 12) + (n % PER_HASH) * 0x18u + 0x15u, b, 3)) return 0;
    *next = (u32)b[0] << 16 | (u32)b[1] << 8 | b[2];
    return 1;
}

/* The file's data blocks in order (count of them), malloc'd; NULL if the chain breaks. */
static u32 *chain(XsSource *s, u32 start, u32 count, int consecutive)
{
    u32 *out = (u32 *)malloc(sizeof(u32) * (count ? count : 1)), n = start;
    for (u32 i = 0; out && i < count; i++) {
        if (!consecutive && ((i && !next_block(s, out[i - 1], &n)) || n == 0xFFFFFFu)) {
            free(out);
            return NULL;
        }
        out[i] = consecutive ? start + i : n;
    }
    return out;
}

/* Reads the blocks list[0..count) into buf, a run of neighbouring backing blocks at a time. */
static int read_blocks(XsSource *s, const u32 *list, u32 count, u8 *buf)
{
    for (u32 i = 0; i < count;) {
        u64 at = data_block(s, list[i]);
        u32 k = 1;
        while (i + k < count && k < RUN && data_block(s, list[i + k]) == at + k) k++;
        if (!xs_read_at(s, s->first + (at << 12), buf + (u64)i * BLOCK, (size_t)k * BLOCK)) return 0;
        i += k;
    }
    return 1;
}

static void latin1_utf8(const u8 *in, unsigned n, char *out, size_t cap)
{
    size_t k = 0;
    for (unsigned i = 0; i < n && k + 3 < cap; i++) {
        if (in[i] < 0x80) out[k++] = (char)in[i];
        else out[k++] = (char)(0xC0 | in[i] >> 6), out[k++] = (char)(0x80 | (in[i] & 0x3F));
    }
    out[k] = 0;
}

static int bad_name(const char *n)
{
    size_t len = strlen(n);
    if (!len || n[len - 1] == '.' || n[len - 1] == ' ' || !strcmp(n, "..")) return 1;
    for (; *n; n++)
        if (strchr("\\/:*?\"<>|", *n) || (unsigned char)*n < 32) return 1;
    return 0;
}

int xs_open_package(XsSource *s, const u8 *head, char *why, size_t cap)
{
    const u8 *d = head + 0x379;
    if (d[0] != 0x24) return _snprintf_s(why, cap, _TRUNCATE, "%s: unexpected STFS volume descriptor", s->root), 0;
    s->kind = XS_PACKAGE;
    s->first = (be32(head + 0x340) + 0xFFFull) & ~0xFFFull;
    s->separation = d[2];
    s->sex = (d[2] & 1) ? 0 : 1;
    s->allocated = be32(d + 0x1C);
    u32 ft_blocks = (u32)(d[3] | d[4] << 8), ft_first = le24(d + 5);
    u32 *list = chain(s, ft_first, ft_blocks, 1);
    u8 *raw = list && ft_blocks ? (u8 *)malloc((size_t)ft_blocks * BLOCK) : NULL;
    int ok = raw && read_blocks(s, list, ft_blocks, raw), n = 0;
    free(list);
    const u8 *t = raw;
    while (ok && (u64)(n + 1) * 0x40 <= (u64)ft_blocks * BLOCK && (t[n * 0x40 + 0x28] & 0x3F)) n++;
    for (int i = 0; ok && i < n; i++) {
        const u8 *e = t + i * 0x40;
        char part[128];
        latin1_utf8(e, e[0x28] & 0x3Fu, part, sizeof part);
        if (bad_name(part)) {
            _snprintf_s(why, cap, _TRUNCATE, "%s: a file in the package has an unusable name", s->root);
            ok = 0;
            break;
        }
        /* the path from the root: each parent's name before it, checked so a loop ends */
        char path[1024];
        _snprintf_s(path, sizeof path, _TRUNCATE, "%s", part);
        int p = (short)(e[0x32] << 8 | e[0x33]), steps = 0;
        while (ok && p >= 0) {
            const u8 *q = t + p * 0x40;
            if (p >= n || ++steps > 64 || !(q[0x28] & 0x80)) { ok = 0; break; }
            char up[128], joined[1024];
            latin1_utf8(q, q[0x28] & 0x3Fu, up, sizeof up);
            _snprintf_s(joined, sizeof joined, _TRUNCATE, "%s\\%s", up, path);
            memcpy(path, joined, sizeof path);
            p = (short)(q[0x32] << 8 | q[0x33]);
        }
        if (!ok) {
            _snprintf_s(why, cap, _TRUNCATE, "%s: the package's folder table is damaged", s->root);
            break;
        }
        if (!(ok = xs_add(s, path, le24(e + 0x2F), be32(e + 0x34), (e[0x28] & 0x80) != 0))) break;
        s->e[s->n - 1].blocks = le24(e + 0x29);
        s->e[s->n - 1].consecutive = (u8)((e[0x28] & 0x40) != 0);
    }
    if (!ok && raw && !*why) _snprintf_s(why, cap, _TRUNCATE, "%s: cannot read the package's file table", s->root);
    if (!raw) _snprintf_s(why, cap, _TRUNCATE, "%s: cannot read the package's file table", s->root);
    free(raw);
    return ok;
}

int xs_package_stream(XsSource *s, const XsEntry *e, XsSink sink, void *ctx)
{
    u64 need = (e->size + BLOCK - 1) / BLOCK;
    if (need > e->blocks) return 0;
    u32 *list = chain(s, (u32)e->where, (u32)need, e->consecutive);
    u8 *buf = list ? (u8 *)malloc((size_t)RUN * BLOCK) : NULL;
    int ok = buf != NULL;
    u64 left = e->size;
    for (u32 i = 0; ok && i < (u32)need; i += RUN) {
        u32 k = (u32)need - i < RUN ? (u32)need - i : RUN;
        ok = read_blocks(s, list + i, k, buf);
        size_t take = left < (u64)k * BLOCK ? (size_t)left : (size_t)k * BLOCK;
        ok = ok && sink(ctx, buf, take);
        left -= take;
    }
    free(buf);
    free(list);
    return ok;
}
