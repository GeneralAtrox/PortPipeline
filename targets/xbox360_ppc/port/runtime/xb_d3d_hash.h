/* xb_d3d.c, data_hash's answers kept per range while no page of it is written (one translation unit with xb_d3d_tex.h, included there; here for
 * the 400-line cap). The switches XB_HASH_KEPT, XB_HASH_KEPT_CHECK, XB_HASH_WIDE, XB_WW_HOT and XB_WW_PROTECT's small ranges */
/* XB_HASH_KEPT (on by default; =0 off, =N: ranges of N bytes and more, 16384 when unset or 1): data_hash's answer is kept per range for a
 * range no byte of which was written since it was hashed, which the guest memory's write generations decide over every page of the whole
 * range (xb_mem_write_gen: the reserve's write watch, which sees every writer). Never a sample or part of the range: a 4 KB check once kept a
 * stale picture (the blue title frame). The vertex and texture hashes read whole buffers every draw: 6.8 ms of every 123 ms gameplay frame
 * on a test laptop (2026-11-14). Each thread keeps its own table. XB_HASH_KEPT_CHECK=1: every kept answer is hashed again and compared, the
 * disagreements counted and logged every 100 frames (none is the proof) */
static size_t hash_kept_min(int geometry)
{
    static long long m = -1;
    if (m == -1) {
        const char *e = getenv("XB_HASH_KEPT");
        long long n = e ? _atoi64(e) : 1;
        m = e && e[0] == '0' && !e[1] ? 0 : n <= 1 ? -2 : n;
    }
    return m == -2 ? (geometry ? 4096u : 16384u) : (size_t)m;
}

static int hash_kept_check_on(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_HASH_KEPT_CHECK"); on = e && e[0] == '1'; }
    return on;
}

typedef struct { u32 a, n, stable; unsigned long long gen, h, pgen; } HashKept;   /* stable: XB_WW_PROTECT small ranges, XB_WW_HOT big ones; pgen: XB_WW_HOT */
static __declspec(thread) HashKept t_hash_kept[4096];
static LONG64 s_hk_asks, s_hk_kept, s_hk_bad, s_hk_rehash_same;   /* XB_HASH_KEPT_CHECK: asks, answers kept, kept answers that differ, rehashes that found the same */

/* XB_HASH_WIDE (on by default, =0 off): the kept answers in a table of 65,536 a thread (on the heap) in place of 4,096, for both sizes of range. Too Human's
 * render thread asks about 4,600 vertex, index and palette ranges a frame and 160 textures: in 4,096 slots they pushed each other out, so 5.6 MB a
 * frame of texture and resolve bytes nobody had written were hashed again (2026-12-20, XB_WW_STATS). Which slot holds an answer never changes an
 * answer: a kept hash is returned only for the same range with no page written since it was hashed, else the bytes are hashed */
static int hash_wide_on(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_HASH_WIDE"); on = !(e && e[0] == '0'); if (on) port_log("kept hashes: 65536 a thread (XB_HASH_WIDE)\n"); }
    return on;
}

/* XB_DRAW_CACHE (xb_d3d_draw_cache.h): the ranges a draw's key hashed, each with the write generation asked before it was hashed. bad: one could not be told */
#define NOTE_RANGES 8u
typedef struct { u32 a, n; unsigned long long gen; } HashNote;
static __declspec(thread) struct { int on, bad; u32 n; HashNote r[NOTE_RANGES]; } t_note;

static void hash_note(u32 a, size_t n, unsigned long long gen)
{
    u32 i;
    if (!t_note.on) return;
    for (i = 0; i < t_note.n && !(t_note.r[i].a == a && t_note.r[i].n == (u32)n); i++) {}
    if (!gen || i == NOTE_RANGES) { t_note.bad = 1; return; }
    if (i < t_note.n) {
        if (gen < t_note.r[i].gen) t_note.r[i].gen = gen;
        return;
    }
    t_note.r[i].a = a, t_note.r[i].n = (u32)n, t_note.r[i].gen = gen, t_note.n++;
}

static __declspec(thread) HashKept t_hash_small[4096], *t_hk_wide, *t_hs_wide;   /* t_hash_small: XB_WW_PROTECT's small ranges */

static __declspec(thread) void *t_fd_table;   /* XB_DRAW_CACHE's, a thread that drew (xb_d3d_draw_cache.h) */

/* A guest thread ends: its wide tables (2.6 MB each) go with it, so a game that makes short-lived threads does not collect them */
void xb_d3d_thread_end(void)
{
    free(t_hk_wide), free(t_hs_wide);
    free(t_fd_table);
    t_hk_wide = t_hs_wide = 0, t_fd_table = 0;
}

static HashKept *hash_slot(u32 a, size_t n, int small)
{
    if (hash_wide_on()) {
        HashKept **t = small ? &t_hs_wide : &t_hk_wide;
        u32 h = a * 0x9e3779b1u ^ (u32)n * 0x85ebca6bu;
        if (!*t && (*t = (HashKept *)calloc(65536u, sizeof(HashKept))) == 0) xb_stop("d3d", "no memory for the kept hashes", 65536u);
        return &(*t)[(h ^ h >> 15) & 65535u];
    }
    return small ? &t_hash_small[((a >> 4) * 2654435761u ^ (u32)n * 40503u) & 4095u] : &t_hash_kept[((a >> 12) * 2654435761u ^ (u32)n * 40503u ^ a) & 4095u];
}

/* XB_WW_PROTECT, a range under the size kept above: its hash is kept too while every page of it is trusted (xb_mem_protect.h: answered without a
 * kernel call). A range hashed alike at two draws running asks write watch before it is hashed, so its pages can become trusted; one that changes
 * does not ask at all, as before */
static unsigned long long data_hash_small(u32 a, size_t n)
{
    HashKept *e = hash_slot(a, n, 1);
    unsigned long long now = 0, top = xb_mem_write_gen_quiet(a, (u32)n, &now), h;
    int same = e->a == a && e->n == (u32)n;
    if (top != ~0ull && same && e->gen && top <= e->gen) {   /* no page written since it was hashed */
        if (hash_kept_check_on()) {
            InterlockedIncrement64(&s_hk_asks), InterlockedIncrement64(&s_hk_kept);
            if (data_hash(a, n) != e->h) InterlockedIncrement64(&s_hk_bad);
        }
        hash_note(a, n, now);
        return e->h;
    }
    /* asked at its 2nd, 4th, 8th ... alike hash running: a range rewritten with the same bytes every frame does not ask every time */
    if (top == ~0ull && (!same || e->stable < 2u || (e->stable & (e->stable - 1u)) || (xb_mem_stats_on() && InterlockedIncrement64(&xb_hash_stats[28]), xb_mem_write_gen(a, (u32)n, &now) == ~0ull))) now = 0;
    h = data_hash(a, n), hash_note(a, n, now);
    if (xb_mem_stats_on()) InterlockedAdd64(&xb_hash_stats[0], (LONG64)n);
    e->stable = same && e->h == h ? e->stable + 1u : 0u;
    e->a = a, e->n = (u32)n, e->h = h, e->gen = now;
    return h;
}

/* XB_WW_HOT (on by default, =0 off): a range of 64 KB or less found written at each of its last two asks is hashed without asking write watch, and
 * that hash is not kept (gen 0: never returned for a later ask), seven times in eight; the eighth asks again and a range found unwritten leaves
 * the set. Asking cost a kernel call, about 1 us, for ranges rewritten every frame (Too Human's skinning palettes and per-frame buffers, about
 * 430 a frame, 2026-12-20); hashing 4 to 64 KB costs less. The hash is the same either way: only whether one is kept changes */
static int ww_hot_on(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_WW_HOT"); on = !(e && e[0] == '0'); if (on) port_log("kept hashes: ranges written every ask hashed without asking (XB_WW_HOT)\n"); }
    return on;
}

static unsigned long long data_hash_kept(u32 a, size_t n, int geometry)
{
    size_t min = hash_kept_min(geometry);
    unsigned long long now = 0, top, h;
    HashKept *e;
    int check;
    if (min && n && n < min && xb_mem_protect_on()) return data_hash_small(a, n);
    if (min && n >= min && n <= 65536u && ww_hot_on()) {   /* XB_WW_HOT: a range written at each of its last asks is hashed without one, not kept */
        e = hash_slot(a, n, 0);
        if (e->a == a && e->n == (u32)n && e->stable >= 2u && (e->stable & 7u)) {
            e->stable++, e->gen = 0;
            if (xb_mem_stats_on()) InterlockedIncrement64(&xb_hash_stats[6]), InterlockedAdd64(&xb_hash_stats[7], (LONG64)n);
            hash_note(a, n, 0);
            return e->h = data_hash(a, n);
        }
    }
    if (!min || n < min || n > 0xffffffffu || (top = xb_mem_write_gen(a, (u32)n, &now)) == ~0ull) {
        if (xb_mem_stats_on()) InterlockedAdd64(&xb_hash_stats[2], (LONG64)n);
        hash_note(a, n, 0);
        if (min && n >= min && n <= 65536u && ww_hot_on()) {   /* not known: written in this frame (XB_WW_FRAME), which counts for XB_WW_HOT as a write found does */
            e = hash_slot(a, n, 0);
            e->stable = e->a == a && e->n == (u32)n ? e->stable + 1u : 0u, e->a = a, e->n = (u32)n, e->gen = e->pgen = 0;
        }
        return data_hash(a, n);
    }
    hash_note(a, n, now);
    e = hash_slot(a, n, 0);
    check = hash_kept_check_on();
    if (check) InterlockedIncrement64(&s_hk_asks);
    if (e->a == a && e->n == (u32)n && e->gen && top <= e->gen) {   /* no page of the range written since it was hashed */
        if (check) {
            static unsigned said_frame = ~0u;
            InterlockedIncrement64(&s_hk_kept);
            if (data_hash(a, n) != e->h) InterlockedIncrement64(&s_hk_bad);
            if (s_frame % 100u == 0u && said_frame != s_frame) {
                said_frame = s_frame;
                port_log("hash kept check (XB_HASH_KEPT_CHECK) at frame %u: %lld asks, %lld kept, %lld kept answers differ from a fresh hash; %lld written ranges hashed the same\n",
                         s_frame, s_hk_asks, s_hk_kept, s_hk_bad, s_hk_rehash_same);
            }
        }
        return e->h;
    }
    if (xb_mem_stats_on()) {   /* bytes hashed again: geometry or not, a new range or the same one written, by size */
        InterlockedAdd64(&xb_hash_stats[1], (LONG64)n), InterlockedIncrement64(&xb_hash_stats[3]);
        InterlockedAdd64(&xb_hash_stats[4], (LONG64)((n + 4095u) >> 12));
        InterlockedAdd64(&xb_hash_stats[5], (LONG64)(e->a == a && e->n == (u32)n && e->gen ? xb_mem_pages_after(a, (u32)n, e->gen) : (u32)((n + 4095u) >> 12)));
        InterlockedAdd64(&xb_hash_stats[8 + (n < 16384u ? 0 : n < 65536u ? 1 : n < 262144u ? 2 : n < 1048576u ? 3 : 4) + (e->a == a && e->n == (u32)n ? 5 : 0) + (geometry ? 0 : 10)], (LONG64)n);
    }
    if (ww_hot_on()) e->stable = e->a == a && e->n == (u32)n && e->pgen && top > e->pgen ? e->stable + 1u : 0u;   /* written since the last ask that asked */
    h = data_hash(a, n);
    if (check && e->a == a && e->n == (u32)n && e->h == h) InterlockedIncrement64(&s_hk_rehash_same);
    e->a = a, e->n = (u32)n, e->gen = now, e->h = h, e->pgen = now;
    return h;
}
/* Geometry often redraws the same mid-sized ranges in several passes. Use
 * write watch there at one page and above. Untracked ranges still hash all their bytes. */
#define geometry_hash(a, n) data_hash_kept((a), (n), 1)
#define data_hash(a, n) data_hash_kept((a), (n), 0)
