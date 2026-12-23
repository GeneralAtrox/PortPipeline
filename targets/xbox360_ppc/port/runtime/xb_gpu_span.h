/* xb_gpu_geometry.h, XB_SPAN_MEMO: a mesh drawn again in the frame it was made in reads the bytes its first draw put in the ring.
 * The vertex cache (xb_d3d_vtx_cache.h) gives a mesh its own host buffer only once it has lived into a second frame, so the depth, shadow and
 * colour passes over a mesh that changes every frame each copied the same rows into the ring again.
 *
 * The key is the cache's own: a hash of everything the conversion read, made at this draw (write-watch answers included), so a guest write
 * between two draws gives another key and a fresh upload. An address is never the key. A slice stands only while its ring has not been
 * discarded since (generation): no-overwrite maps go to unused bytes alone, so until then nothing has written over it.
 * XB_SPAN_MEMO=0 uploads every draw, as before. =check hashes the rows at every hit against those uploaded, counts what differs in the log and
 * uploads those again */
#define SPAN_SLOTS 1024u
static struct { u64 key, sum; UINT size, offset; u32 gen; } s_span[2][SPAN_SLOTS];   /* 0 the vertex ring's, 1 the index ring's */
static __declspec(thread) u64 t_span_key;   /* the draw being made: xb_gpu_span_key, 0 none */

void xb_gpu_span_key(u64 key) { t_span_key = key; }

static int span_memo(void)   /* 0 off, 1 on, 2 checked */
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_SPAN_MEMO"); on = !e ? 1 : e[0] == '0' ? 0 : e[0] == 'c' ? 2 : 1; }
    return on;
}

static u64 span_sum(const void *data, UINT size)
{
    const unsigned char *p = (const unsigned char *)data;
    u64 h = 0xcbf29ce484222325ull;
    UINT i;
    for (i = 0; i < size; i++) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}

static unsigned span_slot(void) { return (unsigned)((t_span_key * 0x9e3779b97f4a7c15ull) >> 54); }

/* The earlier slice holding these bytes: 1 and its offset, or 0 */
static int span_find(int index, u32 gen, const void *data, UINT size, UINT *offset)
{
    static u64 hits, bad;
    const unsigned k = span_slot();
    if (!t_span_key || !span_memo()) return 0;
    if (s_span[index][k].key != t_span_key || s_span[index][k].size != size || s_span[index][k].gen != gen) return 0;
    if (span_memo() == 2) {
        const int differs = s_span[index][k].sum != span_sum(data, size);
        if (differs && !bad++) port_log("span memo (XB_SPAN_MEMO=check): a kept slice of the %s ring held other bytes than its draw\n", index ? "index" : "vertex");
        if (++hits % 10000u == 0) port_log("span memo (XB_SPAN_MEMO=check): %llu uploads saved, %llu would have drawn other bytes\n", hits, bad);
        if (differs) return 0;
    }
    *offset = s_span[index][k].offset;
    return 1;
}

static void span_note(int index, u32 gen, const void *data, UINT size, UINT offset)
{
    const unsigned k = span_slot();
    if (!t_span_key || !span_memo()) return;
    s_span[index][k].key = t_span_key, s_span[index][k].size = size, s_span[index][k].offset = offset, s_span[index][k].gen = gen;
    if (span_memo() == 2) s_span[index][k].sum = span_sum(data, size);
}
