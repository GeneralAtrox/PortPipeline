/* xb_mem.c's xb_mem_write_gen (one translation unit with it, after its write generations and xb_mem_protect.h) and XB_WW_FRAME.
 *
 * XB_WW_FRAME (on by default; =0 off: a written range is collected at its first ask, as before). Collecting a range's writes resets write watch, which
 * makes Windows flush those pages from every core's translation cache in the middle of the frame, while the game's threads write them. A buffer the
 * game fills every frame was collected so every frame, only to be found written again in the next. Here:
 *  - a page found written is remembered for the rest of the frame, and a range that touches it is answered "not known" (~0, the caller hashes the
 *    bytes) with no kernel call. That answer is always right: only a kept hash can be stale, never a fresh one;
 *  - after the frame's Swap the blocks (64 KB) found written are collected together, one reset for each run of neighbours. A block written frame after
 *    frame is left as it is and collected one frame in 64;
 *  - a block whose ranges have cost WF_HASHED bytes of hashing in the frame is collected at once, as before: a buffer written once and drawn from many
 *    times is hashed once, not at every draw.
 * A range found unwritten is not remembered: the game may write it later in the same frame. XB_WW_PROTECT answers those without a kernel call, and a
 * write to one is seen, whenever it comes. XB_HASH_KEPT_CHECK=1 hashes every kept answer again */
#define WF_HASHED 65536u
#define WF_BLOCKS 65536u
/* Physical allocations occupy 0x20000000..0x3fffffff. One bit per 4 KB
 * page (16 KB total). A set bit forces a fresh hash and can survive Swap
 * when a hot block was deliberately left uncollected. A clear bit never
 * certifies cleanliness. Only the live write protection bitmap can do that. */
#define WF_FIRST 0x20000u
#define WF_PAGES 0x20000u
static volatile LONG64 s_wf_bits[WF_PAGES / 64u];
static int s_wf_bitmap;
static int s_wf = -1;
static u32 *s_wf_page, *s_wf_block, *s_wf_cost;   /* per page: the frame it was found written; per block: the frame it was queued, and what it cost since */
static u32 *s_wf_seen;                            /* per block: frames running it was queued */
static u32 *s_wf_queue, s_wf_frame = 1;
static volatile LONG s_wf_n;
static volatile LONG64 s_wfs[5];   /* XB_WW_STATS: asks answered so, asks collected in the frame, blocks queued, collections after a Swap, their pages */

static int wf_on(void)
{
    if (s_wf < 0) {
        const char *e = getenv("XB_WW_FRAME");
        u32 *t = !(e && e[0] == '0') && s_ww ? (u32 *)VirtualAlloc(NULL, ((0x100000000ull >> 12) + 4u * WF_BLOCKS) * 4u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE) : NULL;
        if (t) {
            const char *bitmap = getenv("XB_WW_BITMAP");
            s_wf_bitmap = !(bitmap && *bitmap == '0');
            s_wf_page = t, t += 0x100000000ull >> 12;
            s_wf_block = t, s_wf_cost = t + WF_BLOCKS, s_wf_seen = t + 2u * WF_BLOCKS, s_wf_queue = t + 3u * WF_BLOCKS;
        }
        MemoryBarrier();
        s_wf = t != NULL;
        port_log("guest memory: written pages collected after the frame (XB_WW_FRAME) %s\n", t ? "on" : "off");
    }
    return s_wf;
}

static int wf_room(u32 p0, u32 p1, u32 n)   /* whether hashing n more bytes of p0..p1 is still cheaper than collecting it */
{
    u32 b = p0 >> 4;
    if (n > WF_HASHED || p1 - p0 >= 32u) return 0;
    if (s_wf_block[b] != s_wf_frame) return 1;
    return (s_wf_cost[b] += n) <= WF_HASHED;
}

static int wf_found(u32 page, u32 p0, u32 p1, u32 n)   /* write watch named page: 1 when p0..p1 is left for the frame's end */
{
    u32 b = page >> 4, f = s_wf_frame;
    if (!wf_room(p0, p1, n)) return 0;
    if (s_wf_bitmap && page - WF_FIRST < WF_PAGES) {
        u32 bit = page - WF_FIRST;
        if (!WP_BIT(s_wf_bits, bit)) WP_SET(s_wf_bits, bit);
    } else s_wf_page[page] = f;
    if ((u32)InterlockedExchange((volatile LONG *)&s_wf_block[b], (LONG)f) != f) {
        LONG at = InterlockedIncrement(&s_wf_n) - 1;
        s_wf_cost[b] = b == p0 >> 4 ? n : 0;
        if (at < (LONG)WF_BLOCKS) s_wf_queue[at] = b;
    }
    return 1;
}

static void wf_clear(u32 p0, u32 p1)
{
    if (!s_wf_bitmap || p1 < WF_FIRST || p0 >= WF_FIRST + WF_PAGES) return;
    p0 = p0 < WF_FIRST ? 0 : p0 - WF_FIRST;
    p1 = p1 >= WF_FIRST + WF_PAGES ? WF_PAGES - 1 : p1 - WF_FIRST;
    for (u32 w = p0 >> 6; w <= p1 >> 6; w++) {
        u64 mask = w == p0 >> 6 ? ~0ull << (p0 & 63u) : ~0ull;
        if (w == p1 >> 6) mask &= ~0ull >> (63u - (p1 & 63u));
        if ((u64)s_wf_bits[w] & mask) InterlockedAnd64(&s_wf_bits[w], (LONG64)~mask);
    }
}

static int wf_known(u32 p0, u32 p1, u32 n)   /* a page of p0..p1 was found written in this frame, and the range is to be hashed for it */
{
    if (n > WF_HASHED || p1 - p0 >= 32u) return 0;
    if (s_wf_bitmap && p0 >= WF_FIRST && p1 < WF_FIRST + WF_PAGES) {
        u32 lo = p0 - WF_FIRST, hi = p1 - WF_FIRST;
        for (u32 w = lo >> 6; w <= hi >> 6; w++) {
            unsigned long bit;
            u64 bits = (u64)s_wf_bits[w];
            if (w == lo >> 6) bits &= ~0ull << (lo & 63u);
            if (w == hi >> 6) bits &= ~0ull >> (63u - (hi & 63u));
            if (_BitScanForward64(&bit, bits)) {
                u32 p = WF_FIRST + w * 64u + bit;
                if (s_wf_block[p >> 4] != s_wf_frame) return wf_found(p, p0, p1, n);
                if (!wf_room(p0, p1, n)) return 0;
                if (s_wp_stats) InterlockedIncrement64(&s_wfs[0]);
                return 1;
            }
        }
        return 0;
    }
    for (u32 p = p0; p <= p1; p++)
        if (s_wf_page[p] == s_wf_frame) {
            if (!wf_room(p0, p1, n)) return 0;
            if (s_wp_stats) InterlockedIncrement64(&s_wfs[0]);
            return 1;
        }
    return 0;
}

static void wf_collected(u32 p0, u32 p1)   /* p0..p1 was collected inside the frame: its hashes can be kept again */
{
    if (s_wf <= 0) return;
    wf_clear(p0, p1);
    for (u32 p = p0; p <= p1; p++) s_wf_page[p] = 0;
    for (u32 b = p0 >> 4; b <= p1 >> 4; b++) s_wf_cost[b] = 0;
}

static int wf_order(const void *x, const void *y)
{
    u32 a = *(const u32 *)x, b = *(const u32 *)y;
    return a < b ? -1 : a > b;
}

/* After a frame's Swap (xb_d3d_draw.h): the blocks found written, collected */
void xb_mem_frame_end(void)
{
    u32 n, i, j, k = 0, f = s_wf_frame;
    if (!wf_on()) return;
    n = (u32)InterlockedExchange(&s_wf_n, 0);
    if (n > WF_BLOCKS) n = WF_BLOCKS;
    s_wf_frame = f + 1u ? f + 1u : 1u;
    for (i = 0; i < n; i++) {
        u32 b = s_wf_queue[i], was = s_wf_seen[b] >> 8;
        u32 run = was + 1u == (f & 0xffffffu) ? (s_wf_seen[b] & 255u) + 1u : 1u;   /* the frame it was last queued, and how many running */
        s_wf_seen[b] = (f & 0xffffffu) << 8 | (run < 255u ? run : 255u);
        if (run < 3u || !((f + b) & 63u)) s_wf_queue[k++] = b;
    }
    if (s_wp_stats) InterlockedAdd64(&s_wfs[2], n);
    qsort(s_wf_queue, k, sizeof *s_wf_queue, wf_order);
    for (i = 0; i < k; i = j) {
        u32 b = s_wf_queue[i];
        ULONG_PTR count = XB_WW_PAGES;
        DWORD gran;
        for (j = i + 1u; j < k && s_wf_queue[j] == b + (j - i) && j - i < XB_WW_PAGES / 16u; j++) {}
        AcquireSRWLockExclusive(&s_ww_lock);
        wf_clear(b << 4, ((b + j - i) << 4) - 1u);
        s_gen++;
        if (GetWriteWatch(WRITE_WATCH_FLAG_RESET, tc_base + ((size_t)b << 16), (size_t)(j - i) << 16, s_ww_at, &count, &gran))
            for (u32 p = b << 4; p < (b + (j - i)) << 4; p++) ww_new(p);
        else
            for (ULONG_PTR p = 0; p < count; p++) ww_new((u32)((size_t)((u8 *)s_ww_at[p] - tc_base) >> 12));
        ReleaseSRWLockExclusive(&s_ww_lock);
        if (s_wp_stats) InterlockedIncrement64(&s_wfs[3]), InterlockedAdd64(&s_wfs[4], (LONG64)count);
    }
    if (s_wp_stats && f % 100u == 0u)
        port_log("ww frame at frame memo %u (XB_WW_FRAME): %lld asks answered \"hash it\", %lld collected inside a frame; %lld blocks queued, %lld collections after a Swap of %lld pages\n", f,
                 s_wfs[0], s_wfs[1], s_wfs[2], s_wfs[3], s_wfs[4]);
}

u64 xb_mem_write_gen(u32 a, u32 n, u64 *now)
{
    u32 p0 = a >> 12, p1, i;
    u64 top = 0;
    ULONG_PTR count = 1;
    DWORD gran;
    PVOID one;
    u8 *lo;
    size_t size;
    UINT failed;
    if (!s_ww || !n || (u64)a + n > 0x100000000ull) return ~0ull;
    p1 = (u32)(((u64)a + n - 1u) >> 12);
    if (p1 - p0 >= XB_WW_PAGES) return ~0ull;
    if (s_wp) {
        if ((top = xb_mem_write_gen_quiet(a, n, now)) != ~0ull) return wp_stats(), top;
        InterlockedIncrement64(&s_wps[1]);
    }
    if (wf_on() && wf_known(p0, p1, n)) return ~0ull;
    lo = tc_base + ((size_t)p0 << 12), size = (size_t)(p1 - p0 + 1u) << 12;
    AcquireSRWLockShared(&s_ww_lock);
    failed = GetWriteWatch(0, lo, size, &one, &count, &gran);
    if (!failed && !count) {
        top = ww_top(p0, p1);
        *now = s_gen;
        ReleaseSRWLockShared(&s_ww_lock);
        if (s_wp) wp_try(p0, p1);
        return top;
    }
    ReleaseSRWLockShared(&s_ww_lock);
    if (!failed && s_wf > 0) {
        if (wf_found((u32)((size_t)((u8 *)one - tc_base) >> 12), p0, p1, n)) return ~0ull;
        if (s_wp_stats) InterlockedIncrement64(&s_wfs[1]);
    }

    /* The one-address probe can also fail if it cannot report all writes.
     * Always collect under the writer lock, even if another caller collected
     * the same range while this caller was acquiring it. */
    AcquireSRWLockExclusive(&s_ww_lock);
    count = XB_WW_PAGES;
    wf_collected(p0, p1);   /* before the reset: a write after it is found by the next ask's probe */
    if (GetWriteWatch(WRITE_WATCH_FLAG_RESET, lo, size, s_ww_at, &count, &gran)) {
        ++s_gen;
        for (i = p0; i <= p1; i++) ww_new(i);
        top = ~0ull;
    } else {
        if (count) ++s_gen;
        for (i = 0; i < (u32)count; i++) ww_new((u32)((size_t)((u8 *)s_ww_at[i] - tc_base) >> 12));
        top = ww_top(p0, p1);
    }
    *now = s_gen;
    ReleaseSRWLockExclusive(&s_ww_lock);
    if (s_wp && top != ~0ull) wp_try(p0, p1);
    return top;
}
