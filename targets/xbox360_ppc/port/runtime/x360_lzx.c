/* LZX expansion for an XEX's "normal" compression, for setup (x360_setup.h). The same decoder as tools/lzx.py, which
 * was written from the published LZX format (Microsoft's CAB LZX / LZX DELTA specification); no third-party code.
 *
 * Framing. After decryption the payload is a chain of blocks. The first block's size and SHA-1 are in the file format
 * header; a block starts with the next block's size and SHA-1 (4 + 20 bytes), then holds chunks, each a 16-bit
 * big-endian size and that many bytes. A block's SHA-1 covers all of it; a size of 0 ends the chain. Each chunk is one
 * LZX frame (32768 bytes of output, fewer for the last): its bits are read 16 at a time (little-endian words, most
 * significant bit first) and start afresh, while the window, the three repeat offsets and the tree lengths carry over. */
#include <windows.h>
#include <bcrypt.h>
#include <stdlib.h>
#include <string.h>
#include "x360_setup.h"

#pragma comment(lib, "bcrypt.lib")

#define FRAME 32768u
#define MAIN_BASE 256
#define LEN_SYMS 249
#define PRE_SYMS 20
#define MAX_SLOTS 194

typedef struct { u32 *t; int bits; } Tree; /* entry: symbol << 5 | length; 0 where no code */
typedef struct { const u8 *start, *p, *end; u64 buf; int cnt, bad; } Bits;
typedef struct {
    u32 extra[MAX_SLOTS], base[MAX_SLOTS];
    int slots, block_type, header_read;
    u8 main_len[MAIN_BASE + 8 * MAX_SLOTS], len_len[LEN_SYMS];
    u32 r[3], block_left, e8_size, pos, size;
    Tree main, len, aligned;
    u8 *out;
    const char *err;
} Lzx;

static void fill(Bits *b, int need)
{
    while (b->cnt < need) {
        u32 w = b->p + 1 < b->end ? (u32)(b->p[0] | b->p[1] << 8) : b->p < b->end ? b->p[0] : 0;
        if (b->p > b->end + 8) b->bad = 1; /* past the frame and its padding */
        b->p += 2;
        b->buf = b->buf << 16 | w;
        b->cnt += 16;
    }
}

static u32 get(Bits *b, int n)
{
    if (!n) return 0;
    fill(b, n);
    b->cnt -= n;
    return (u32)(b->buf >> b->cnt) & ((1u << n) - 1u);
}

static int sym(Lzx *z, Bits *b, const Tree *t)
{
    if (!t->t) return z->err = "invalid Huffman code", -1;
    fill(b, t->bits);
    u32 e = t->t[(b->buf >> (b->cnt - t->bits)) & ((1u << t->bits) - 1u)];
    if (!e) return z->err = "invalid Huffman code", -1;
    b->cnt -= (int)(e & 31);
    return (int)(e >> 5);
}

/* A canonical Huffman table over lengths[0..n); the old one is freed. 0 when over-subscribed. */
static int build(Tree *t, const u8 *lengths, int n)
{
    int top = 0;
    free(t->t);
    t->t = NULL, t->bits = 0;
    for (int i = 0; i < n; i++)
        if (lengths[i] > top) top = lengths[i];
    if (!top) return 1;
    if (!(t->t = (u32 *)calloc((size_t)1 << top, sizeof(u32)))) return 0;
    t->bits = top;
    u32 code = 0;
    for (int ln = 1; ln <= top; ln++, code <<= 1)
        for (int s = 0; s < n; s++) {
            if (lengths[s] != ln) continue;
            u32 lo = code << (top - ln), hi = lo + (1u << (top - ln));
            if (hi > (1u << top)) return 0;
            for (u32 k = lo; k < hi; k++) t->t[k] = (u32)s << 5 | (u32)ln;
            code++;
        }
    return 1;
}

/* The pretree, then the delta-coded lengths[lo..hi). */
static int read_tree(Lzx *z, Bits *b, u8 *lengths, int lo, int hi)
{
    u8 pre[PRE_SYMS];
    Tree pt = {NULL, 0};
    for (int i = 0; i < PRE_SYMS; i++) pre[i] = (u8)get(b, 4);
    if (!build(&pt, pre, PRE_SYMS)) return free(pt.t), z->err = "over-subscribed Huffman tree", 0;
    int i = lo, ok = 1;
    while (ok && i < hi) {
        int s = sym(z, b, &pt), run, val;
        if (s < 0) { ok = 0; break; }
        if (s <= 16) {
            lengths[i] = (u8)((lengths[i] - s + 17) % 17);
            i++;
            continue;
        }
        if (s == 17) run = 4 + (int)get(b, 4), val = 0;
        else if (s == 18) run = 20 + (int)get(b, 5), val = 0;
        else {
            run = 4 + (int)get(b, 1);
            int d = sym(z, b, &pt);
            if (d < 0 || d > 16) { z->err = "bad pretree run symbol"; ok = 0; break; }
            val = (lengths[i] - d + 17) % 17;
        }
        if (i + run > hi) { z->err = "pretree run past the end of the tree"; ok = 0; break; }
        memset(lengths + i, val, (size_t)run);
        i += run;
    }
    free(pt.t);
    return ok;
}

static int block_header(Lzx *z, Bits *b)
{
    int kind = (int)get(b, 3);
    if (kind < 1 || kind > 3) return z->err = "bad LZX block type", 0;
    u32 hi = get(b, 16), lo = get(b, 8);
    z->block_type = kind, z->block_left = hi << 8 | lo;
    if (kind == 3) return 1;
    if (kind == 2) {
        u8 lens[8];
        for (int i = 0; i < 8; i++) lens[i] = (u8)get(b, 3);
        if (!build(&z->aligned, lens, 8)) return z->err = "over-subscribed Huffman tree", 0;
    }
    int main_n = MAIN_BASE + 8 * z->slots;
    if (!read_tree(z, b, z->main_len, 0, MAIN_BASE) || !read_tree(z, b, z->main_len, MAIN_BASE, main_n) ||
        !read_tree(z, b, z->len_len, 0, LEN_SYMS))
        return 0;
    if (!build(&z->main, z->main_len, main_n) || !build(&z->len, z->len_len, LEN_SYMS)) return z->err = "over-subscribed Huffman tree", 0;
    return 1;
}

static int symbols(Lzx *z, Bits *b, u32 run, u32 goal)
{
    u32 end = z->pos + run, r0 = z->r[0], r1 = z->r[1], r2 = z->r[2];
    int aligned = z->block_type == 2 && z->aligned.t;
    while (z->pos < end) {
        int s = sym(z, b, &z->main);
        if (s < 0) return z->err = "invalid main tree code", 0;
        if (s < MAIN_BASE) {
            z->out[z->pos++] = (u8)s;
            continue;
        }
        s -= MAIN_BASE;
        u32 length = (u32)(s & 7) + 2, slot = (u32)s >> 3, off;
        if (length == 9) {
            int l = sym(z, b, &z->len);
            if (l < 0) return z->err = "invalid length tree code", 0;
            length += (u32)l;
        }
        if (slot >= (u32)z->slots) return z->err = "bad position slot", 0;
        if (slot == 0) off = r0;
        else if (slot == 1) off = r1, r1 = r0, r0 = off;
        else if (slot == 2) off = r2, r2 = r0, r0 = off;
        else {
            u32 nb = z->extra[slot], v = 0;
            if (aligned && nb >= 3) {
                if (nb > 3) v = get(b, (int)nb - 3) << 3;
                int a = sym(z, b, &z->aligned);
                if (a < 0) return z->err = "invalid aligned tree code", 0;
                v += (u32)a;
            } else v = get(b, (int)nb);
            off = z->base[slot] - 2 + v;
            r2 = r1, r1 = r0, r0 = off;
        }
        if (off == 0 || off > z->pos) return z->err = "a match offset outside the data decoded so far", 0;
        if (length > goal - z->pos) return z->err = "a match crosses the end of its frame", 0;
        for (u32 k = 0; k < length; k++, z->pos++) z->out[z->pos] = z->out[z->pos - off];
    }
    z->r[0] = r0, z->r[1] = r1, z->r[2] = r2;
    if (z->pos != end) return z->err = "a match crosses the end of its block", 0;
    return 1;
}

static int raw(Lzx *z, const u8 *chunk, u32 n, u32 at, u32 goal)
{
    u32 take = z->block_left;
    if (take > goal - z->pos) take = goal - z->pos;
    if (at > n) return z->err = "uncompressed block runs short of its frame", 0;
    if (take > n - at) take = n - at;
    memcpy(z->out + z->pos, chunk + at, take);
    z->pos += take, z->block_left -= take;
    if (z->pos < goal && z->block_left) return z->err = "uncompressed block runs short of its frame", 0;
    if (!z->block_left && z->pos < goal) return z->err = "a block ends inside an uncompressed frame", 0;
    return 1;
}

static int feed(Lzx *z, const u8 *chunk, u32 n, u32 want)
{
    u32 goal = z->pos + want;
    Bits b = {chunk, chunk, chunk + n, 0, 0, 0};
    if (z->block_type == 3 && z->block_left) return raw(z, chunk, n, 0, goal);
    if (!z->header_read) {
        z->header_read = 1;
        if (get(&b, 1)) {
            u32 hi = get(&b, 16);
            z->e8_size = hi << 16 | get(&b, 16);
        }
    }
    while (z->pos < goal) {
        if (!z->block_left) {
            if (!block_header(z, &b)) return 0;
            if (z->block_type == 3) {
                u32 used = (u32)(b.p - b.start) * 8u - (u32)b.cnt, at = (used + (16 - used % 16)) / 8;
                if (at + 12 > n) return z->err = "uncompressed block runs short of its frame", 0;
                for (int k = 0; k < 3; k++) memcpy(&z->r[k], chunk + at + 4 * k, 4);
                return raw(z, chunk, n, at + 12, goal);
            }
        }
        u32 run = z->block_left < goal - z->pos ? z->block_left : goal - z->pos;
        if (!symbols(z, &b, run, goal)) return 0;
        z->block_left -= run;
        if (b.bad) return z->err = "a frame's bits run past its end", 0;
    }
    return 1;
}

/* The E8 (call) translation undone, when the stream asked for it. */
static void translate(Lzx *z)
{
    u32 frames = (z->pos + FRAME - 1) / FRAME;
    if (!z->e8_size) return;
    for (u32 fr = 0; fr < frames && fr < 32768u; fr++) {
        u32 a = fr * FRAME, e = a + FRAME < z->pos ? a + FRAME : z->pos;
        if (e - a <= 10) continue;
        for (u32 i = a; i < e - 10; i++) {
            if (z->out[i] != 0xE8) continue;
            s32 v;
            memcpy(&v, z->out + i + 1, 4);
            if (v >= -(s32)i && v < (s32)z->e8_size) {
                s32 fixed = v >= 0 ? v - (s32)i : v + (s32)z->e8_size;
                memcpy(z->out + i + 1, &fixed, 4);
            }
            i += 4;
        }
    }
}

int xs_lzx_expand(const u8 *payload, size_t n, u32 first_size, const u8 first_sha1[20], u32 window, u8 *out, u32 out_size,
                  char *why, size_t cap)
{
    static const int k_slots[] = {30, 32, 34, 36, 38, 42, 50, 66, 98, 130, 194}; /* window bits 15..25 */
    Lzx *z = (Lzx *)calloc(1, sizeof *z);
    int bits = 0, ok = z != NULL;
    while (bits < 31 && (1u << bits) < window) bits++;
    if (ok && ((1u << bits) != window || bits < 15 || bits > 25)) z->err = "unusable LZX window size", ok = 0;
    if (ok) {
        z->slots = k_slots[bits - 15], z->out = out, z->size = out_size;
        z->r[0] = z->r[1] = z->r[2] = 1;
        for (int s = 0, at = 0; s < z->slots; s++) {
            z->extra[s] = s < 4 ? 0u : (u32)((s - 2) / 2 < 17 ? (s - 2) / 2 : 17);
            z->base[s] = (u32)at;
            at += 1 << z->extra[s];
        }
    }
    size_t pos = 0;
    u32 size = first_size;
    u8 sha[20], got[20];
    if (ok) memcpy(sha, first_sha1, 20);
    while (ok && size) {
        if (size < 24 || pos + size > n) { z->err = "a block runs past the end of the file"; ok = 0; break; }
        const u8 *data = payload + pos;
        if (!BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA1_ALG_HANDLE, NULL, 0, (PUCHAR)data, size, got, sizeof got)) || memcmp(got, sha, 20)) {
            z->err = "a block's SHA-1 does not match (wrong key or a damaged file)";
            ok = 0;
            break;
        }
        u32 next = (u32)data[0] << 24 | (u32)data[1] << 16 | (u32)data[2] << 8 | data[3];
        memcpy(sha, data + 4, 20);
        for (u32 p = 24; ok && p + 2 <= size && z->pos < out_size;) {
            u32 len = (u32)data[p] << 8 | data[p + 1];
            if (!len) break;
            if (p + 2 + len > size) { z->err = "a chunk runs past the end of its block"; ok = 0; break; }
            ok = feed(z, data + p + 2, len, out_size - z->pos < FRAME ? out_size - z->pos : FRAME);
            p += 2 + len;
        }
        pos += size, size = next;
    }
    if (ok && z->pos != out_size) z->err = "the decoded size is not the header's", ok = 0;
    if (ok) translate(z);
    else _snprintf_s(why, cap, _TRUNCATE, "LZX: %s", z ? z->err : "out of memory");
    if (z) free(z->main.t), free(z->len.t), free(z->aligned.t);
    free(z);
    return ok;
}
