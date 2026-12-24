/* Deflate (RFC 1951) and its zlib wrapper (zip_write.h): hash chains over a 32 KB window, one step of lazy matching,
 * and each block written whichever way is smallest: stored, the fixed codes or its own. */
#include <stdlib.h>
#include <string.h>
#include "zip_write.h"

enum {
    WINDOW = 32768, INPUT = 131072, TOKENS = 16384,
    HASH_BITS = 15, MIN_MATCH = 4, MAX_MATCH = 258, CHAIN = 24, GOOD = 64,
    LITS = 286, DISTS = 30, LENS = 19, OUT = 65536
};

typedef struct Code {
    u16 bits[288];
    u8 len[288];
} Code;

struct ZipDeflate {
    ZipSink sink;
    void *user;
    int failed;
    u32 base;            /* the stream position of buf[0] */
    u32 have, at, block; /* bytes in buf, the next to match, where the open block starts */
    u32 bit_buf, bit_n, out_n, tokens;
    u32 lit_freq[288], dist_freq[32];
    u32 head[1u << HASH_BITS], prev[WINDOW]; /* stream position + 1, 0: none */
    u16 tok_len[TOKENS], tok_dist[TOKENS];   /* dist 0: tok_len is a literal */
    Code lit, dist, fixed_lit, fixed_dist;
    u8 out[OUT];
    u8 buf[WINDOW + INPUT];
};

static const u16 len_base[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115,
                                 131, 163, 195, 227, 258};
static const u8 len_extra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const u16 dist_base[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025,
                                  1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const u8 dist_extra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12,
                                  13, 13};
static const u8 len_order[LENS] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

static u32 len_code(u32 len)
{
    u32 c = 28;
    while (len_base[c] > len) c--;
    return c;
}

static u32 dist_code(u32 dist)
{
    u32 lo = 0, hi = 29;
    while (lo < hi) {
        u32 mid = (lo + hi + 1) / 2;
        if (dist_base[mid] <= dist) lo = mid;
        else hi = mid - 1;
    }
    return lo;
}

static void drain(ZipDeflate *d)
{
    if (d->out_n && !d->failed && !d->sink(d->user, d->out, d->out_n)) d->failed = 1;
    d->out_n = 0;
}

static void byte_out(ZipDeflate *d, u32 v)
{
    d->out[d->out_n++] = (u8)v;
    if (d->out_n == OUT) drain(d);
}

static void bits_out(ZipDeflate *d, u32 v, u32 n) /* n up to 16 */
{
    d->bit_buf |= v << d->bit_n;
    d->bit_n += n;
    while (d->bit_n >= 8) {
        byte_out(d, d->bit_buf & 255u);
        d->bit_buf >>= 8;
        d->bit_n -= 8;
    }
}

static void align(ZipDeflate *d)
{
    if (d->bit_n) byte_out(d, d->bit_buf & 255u);
    d->bit_buf = d->bit_n = 0;
}

/* The canonical codes of the lengths, each reversed: deflate sends a code's first bit first. */
static void assign(Code *c, u32 n)
{
    u32 count[16] = {0}, next[16] = {0}, code = 0;
    for (u32 i = 0; i < n; i++) count[c->len[i]]++;
    count[0] = 0;
    for (u32 b = 1; b < 16; b++) next[b] = code = (code + count[b - 1]) << 1;
    for (u32 i = 0; i < n; i++) {
        u32 v = c->len[i] ? next[c->len[i]]++ : 0, r = 0;
        for (u32 b = 0; b < c->len[i]; b++) r = r << 1 | (v >> b & 1u);
        c->bits[i] = (u16)r;
    }
}

/* Huffman code lengths of at most limit bits for the n counts. At least two symbols get a code (some readers refuse a
 * tree of one). */
static void build(Code *c, u32 *freq, u32 n, u32 limit)
{
    u16 order[288], parent[576];
    u32 weight[576], count[32] = {0}, used = 0, total = 0, depth[576];
    memset(c->len, 0, sizeof c->len);
    for (u32 i = 0; i < n; i++) used += freq[i] != 0;
    for (u32 i = 0; used < 2; i++)
        if (!freq[i]) freq[i] = 1, used++;
    used = 0;
    for (u32 i = 0; i < n; i++) { /* insertion sort, the rarest first: at most 286 and mostly in runs */
        u32 k = used;
        if (!freq[i]) continue;
        for (; k && freq[order[k - 1]] > freq[i]; k--) order[k] = order[k - 1];
        order[k] = (u16)i;
        used++;
    }
    for (u32 i = 0; i < used; i++) weight[i] = freq[order[i]];
    u32 leaf = 0, node = used, end = used, root = 2 * used - 2;
    while (end <= root) { /* two queues: the leaves, and the joined nodes, which come out in order */
        u32 sum = 0;
        for (int k = 0; k < 2; k++) {
            u32 pick = leaf < used && (node == end || weight[leaf] <= weight[node]) ? leaf++ : node++;
            sum += weight[pick];
            parent[pick] = (u16)end;
        }
        weight[end++] = sum;
    }
    depth[root] = 0;
    for (u32 i = root; i-- > 0;) {
        depth[i] = depth[parent[i]] + 1u;
        if (i < used) count[depth[i] < limit ? depth[i] : limit]++;
    }
    for (u32 b = 1; b <= limit; b++) total += count[b] << (limit - b);
    for (; total > 1u << limit; total--) { /* too long codes were cut to the limit: lengthen shorter ones to pay for it */
        u32 b = limit - 1;
        count[limit]--;
        while (!count[b]) b--;
        count[b]--;
        count[b + 1] += 2;
    }
    for (u32 b = limit, i = 0; b; b--)
        for (u32 k = count[b]; k; k--) c->len[order[i++]] = (u8)b;
    assign(c, n);
}

static u32 cost(const ZipDeflate *d, const Code *lit, const Code *dist)
{
    u32 bits = 0;
    for (u32 i = 0; i < LITS; i++) bits += d->lit_freq[i] * (lit->len[i] + (i > 256 ? len_extra[i - 257] : 0u));
    for (u32 i = 0; i < DISTS; i++) bits += d->dist_freq[i] * (dist->len[i] + (u32)dist_extra[i]);
    return bits;
}

static void tokens_out(ZipDeflate *d, const Code *lit, const Code *dist)
{
    for (u32 i = 0; i < d->tokens; i++) {
        u32 v = d->tok_len[i], far = d->tok_dist[i];
        if (!far) {
            bits_out(d, lit->bits[v], lit->len[v]);
            continue;
        }
        u32 c = len_code(v), k = dist_code(far);
        bits_out(d, lit->bits[257 + c], lit->len[257 + c]);
        bits_out(d, v - len_base[c], len_extra[c]);
        bits_out(d, dist->bits[k], dist->len[k]);
        bits_out(d, far - dist_base[k], dist_extra[k]);
    }
    bits_out(d, lit->bits[256], lit->len[256]);
}

/* A block's own codes: the two length lists run together, their repeats packed (16: the last again, 17 and 18: zeros). */
typedef struct Tree {
    u8 sym[LITS + DISTS], arg[LITS + DISTS];
    u32 n, lits, dists, lens, bits;
    Code code;
} Tree;

static void tree_make(const ZipDeflate *d, Tree *t)
{
    u8 all[LITS + DISTS];
    u32 freq[LENS] = {0}, n;
    memset(t, 0, sizeof *t);
    for (t->lits = LITS; t->lits > 257 && !d->lit.len[t->lits - 1];) t->lits--;
    for (t->dists = DISTS; t->dists > 1 && !d->dist.len[t->dists - 1];) t->dists--;
    memcpy(all, d->lit.len, t->lits);
    memcpy(all + t->lits, d->dist.len, t->dists);
    n = t->lits + t->dists;
    for (u32 i = 0; i < n;) {
        u32 run = 1, v = all[i], sym = v, arg = 0;
        while (i + run < n && all[i + run] == v) run++;
        if (!v && run >= 3) {
            run = run > 138 ? 138 : run;
            sym = run > 10 ? 18 : 17, arg = run - (run > 10 ? 11 : 3);
        } else if (v && i && all[i - 1] == v && run >= 3) {
            run = run > 6 ? 6 : run;
            sym = 16, arg = run - 3;
        } else run = 1;
        t->sym[t->n] = (u8)sym, t->arg[t->n++] = (u8)arg;
        freq[sym]++;
        i += run;
    }
    build(&t->code, freq, LENS, 7);
    for (t->lens = LENS; t->lens > 4 && !t->code.len[len_order[t->lens - 1]];) t->lens--;
    t->bits = 14 + 3 * t->lens;
    for (u32 i = 0; i < t->n; i++)
        t->bits += t->code.len[t->sym[i]] + (t->sym[i] == 16 ? 2u : t->sym[i] == 17 ? 3u : t->sym[i] == 18 ? 7u : 0u);
}

static void tree_out(ZipDeflate *d, const Tree *t)
{
    bits_out(d, t->lits - 257, 5);
    bits_out(d, t->dists - 1, 5);
    bits_out(d, t->lens - 4, 4);
    for (u32 i = 0; i < t->lens; i++) bits_out(d, t->code.len[len_order[i]], 3);
    for (u32 i = 0; i < t->n; i++) {
        u32 s = t->sym[i];
        bits_out(d, t->code.bits[s], t->code.len[s]);
        if (s >= 16) bits_out(d, t->arg[i], s == 16 ? 2 : s == 17 ? 3 : 7);
    }
}

static void block_end(ZipDeflate *d, int last)
{
    u32 n = d->at - d->block, stored = (n / 65535u + 1u) * 40u + n * 8u, fixed, own;
    Tree tree;
    d->lit_freq[256]++;
    fixed = cost(d, &d->fixed_lit, &d->fixed_dist);
    build(&d->lit, d->lit_freq, LITS, 15);
    build(&d->dist, d->dist_freq, DISTS, 15);
    tree_make(d, &tree);
    own = cost(d, &d->lit, &d->dist) + tree.bits;
    if (stored < fixed && stored < own) {
        const u8 *p = d->buf + d->block;
        do {
            u32 k = n > 65535u ? 65535u : n;
            n -= k;
            bits_out(d, last && !n, 3);
            align(d);
            bits_out(d, k, 16);
            bits_out(d, k ^ 0xffffu, 16);
            while (k--) byte_out(d, *p++);
        } while (n);
    } else if (fixed <= own) {
        bits_out(d, (last ? 1u : 0u) | 1u << 1, 3);
        tokens_out(d, &d->fixed_lit, &d->fixed_dist);
    } else {
        bits_out(d, (last ? 1u : 0u) | 2u << 1, 3);
        tree_out(d, &tree);
        tokens_out(d, &d->lit, &d->dist);
    }
    memset(d->lit_freq, 0, sizeof d->lit_freq);
    memset(d->dist_freq, 0, sizeof d->dist_freq);
    d->tokens = 0;
    d->block = d->at;
}

static u32 hash_at(const u8 *p)
{
    return ((u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24) * 2654435761u >> (32 - HASH_BITS);
}

static void insert(ZipDeflate *d, u32 at)
{
    if (at + MIN_MATCH > d->have) return;
    u32 h = hash_at(d->buf + at), pos = d->base + at;
    d->prev[pos % WINDOW] = d->head[h];
    d->head[h] = pos + 1u;
}

/* The longest earlier copy of the bytes at at (before it is inserted): its length, 0 if none. */
static u32 find(const ZipDeflate *d, u32 at, u32 *dist)
{
    u32 room = d->have - at, best = MIN_MATCH - 1, pos = d->base + at;
    const u8 *p = d->buf + at;
    if (room > MAX_MATCH) room = MAX_MATCH;
    if (room < MIN_MATCH) return 0;
    u32 c = d->head[hash_at(p)];
    for (int k = 0; k < CHAIN && c > d->base && pos - (c - 1u) <= WINDOW; k++) {
        const u8 *q = d->buf + (c - 1u - d->base);
        if (q[best] == p[best] && q[0] == p[0]) {
            u32 n = 0;
            while (n < room && q[n] == p[n]) n++;
            if (n > best) {
                best = n, *dist = pos - (c - 1u);
                if (n == room || n >= GOOD) break;
            }
        }
        u32 older = d->prev[(c - 1u) % WINDOW];
        if (older >= c) break;
        c = older;
    }
    return best >= MIN_MATCH ? best : 0;
}

static void token(ZipDeflate *d, u32 v, u32 dist)
{
    d->tok_len[d->tokens] = (u16)v, d->tok_dist[d->tokens++] = (u16)dist;
    if (dist) d->lit_freq[257 + len_code(v)]++, d->dist_freq[dist_code(dist)]++;
    else d->lit_freq[v]++;
}

static void run(ZipDeflate *d, int last)
{
    u32 dist = 0, next = 0, len = d->at < d->have ? find(d, d->at, &dist) : 0;
    while (d->at < d->have) {
        u32 more = 0;
        insert(d, d->at);
        if (len < GOOD && d->at + 1 < d->have) more = find(d, d->at + 1, &next);
        if (len && more <= len) {
            token(d, len, dist);
            for (u32 i = 1; i < len; i++) insert(d, d->at + i);
            d->at += len;
            len = d->at < d->have ? find(d, d->at, &dist) : 0;
        } else {
            token(d, d->buf[d->at++], 0);
            len = more, dist = next;
        }
        if (d->tokens == TOKENS) block_end(d, 0);
    }
    if (last || d->tokens) block_end(d, last); /* the last one may be empty */
}

static void slide(ZipDeflate *d)
{
    u32 keep = d->have > WINDOW ? WINDOW : d->have, cut = d->have - keep;
    memmove(d->buf, d->buf + cut, keep);
    d->base += cut;
    d->have = d->at = d->block = keep;
}

ZipDeflate *zip_deflate_begin(ZipSink sink, void *user)
{
    ZipDeflate *d = (ZipDeflate *)calloc(1, sizeof *d);
    if (!d) return NULL;
    d->sink = sink, d->user = user;
    for (u32 i = 0; i < 288; i++) d->fixed_lit.len[i] = (u8)(i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8);
    for (u32 i = 0; i < 32; i++) d->fixed_dist.len[i] = 5;
    assign(&d->fixed_lit, 288);
    assign(&d->fixed_dist, 32);
    return d;
}

int zip_deflate_feed(ZipDeflate *d, const void *data, size_t n)
{
    const u8 *p = (const u8 *)data;
    while (n && !d->failed) {
        size_t k = sizeof d->buf - d->have;
        if (k > n) k = n;
        memcpy(d->buf + d->have, p, k);
        d->have += (u32)k, p += k, n -= k;
        if (d->have == sizeof d->buf) run(d, 0), slide(d);
    }
    return !d->failed;
}

int zip_deflate_end(ZipDeflate *d)
{
    run(d, 1);
    align(d);
    drain(d);
    int ok = !d->failed;
    free(d);
    return ok;
}
