/* XB_WW_PROTECT (on by default, =0 off): write watch without a kernel call for ranges that stay unwritten (one translation unit with xb_mem.c, after its
 * write generations). xb_mem_write_gen asked Windows (GetWriteWatch) about every range at every draw: about 5,000 kernel calls and 1.15 ms of Too
 * Human's render thread a frame (2026-12-20), almost all for meshes and textures nothing writes. Here a page whose range came back from write watch
 * and that has had no write for some frames is made read-only and marked trusted. A range whose every page is trusted is answered from s_wgen alone.
 * A write to a trusted page by any user-mode thread faults first: wp_fault takes the page out of the trusted set, gives it a new write generation,
 * makes it writable and lets the write run, which write watch then notes as before. So a trusted page's s_wgen is always as new as its last write.
 *  - Making pages read-only: their bits are set "read-only" before VirtualProtect, and the range is asked of write watch again after it: a write
 *    that landed between the first answer and the protection is seen there, and those pages go back to writable, untrusted.
 *  - A page that faulted waits longer before it is protected again (2, 4, ... 256 frames), so a buffer written every frame stays as before.
 *  - Writers that are not user-mode code cannot fault: Windows writing into guest memory for a ReadFile or a socket receive would fail on a
 *    read-only page. Every such call in the kit (xb_file.c NtReadFile, xb_content.c, xb_net_socket.c) calls xb_mem_host_write around it, which
 *    makes those pages writable and new, and no page is protected while one is in flight. An overlapped receive into guest memory (the kernel
 *    writes later, through its own mapping) takes its own pages out for the rest of the run: writable, and never answered (xb_mem_host_async).
 *  - commit and decommit take pages out of the set. Pages below XB_LOW_VIRTUAL_SIZE's read-only window are never touched.
 * Off: no page is ever protected and xb_mem_write_gen runs as before, call for call. XB_WW_STATS=1 logs the counts every 100 frames */
static int s_wp, s_wp_stats;
static volatile LONG64 s_wp_ro[(0x100000000ull >> 12) / 64u], s_wp_ok[(0x100000000ull >> 12) / 64u];   /* read-only by us; trusted */
static u32 *s_wp_frame;   /* the frame a page was last written (fault, host write, commit) */
static u8 *s_wp_faults;   /* how many times a page faulted, for the wait before protecting it again */
static SRWLOCK s_wp_lock = SRWLOCK_INIT;
static volatile LONG s_wp_io;
static volatile LONG64 s_wps[6];   /* XB_WW_STATS: answers without a kernel call, with one, faults, pages protected, runs reverted, host writes */
#define WP_BIT(b, p) (((u64)(b)[(p) >> 6] >> ((p) & 63u)) & 1u)
#define WP_SET(b, p) InterlockedOr64(&(b)[(p) >> 6], (LONG64)(1ull << ((p) & 63u)))
#define WP_CLR(b, p) InterlockedAnd64(&(b)[(p) >> 6], (LONG64) ~(1ull << ((p) & 63u)))

static int wp_all_ok(u32 p0, u32 p1)
{
    for (u32 w = p0 >> 6; w <= p1 >> 6; w++) {
        u64 mask = w == p0 >> 6 ? ~0ull << (p0 & 63u) : ~0ull;
        if (w == p1 >> 6) mask &= ~0ull >> (63u - (p1 & 63u));
        if (((u64)s_wp_ok[w] & mask) != mask) return 0;
    }
    return 1;
}

static void wp_new(u32 p)   /* under s_wp_lock: p was written now (or is about to be) */
{
    s_wp_frame[p] = xb_frame_number();
}

static void wp_open(u32 p0, u32 p1, int gen)   /* under s_wp_lock: every read-only page of p0..p1 writable, untrusted, written now */
{
    for (u32 p = p0; p <= p1; p++) {
        if (!WP_BIT(s_wp_ro, p)) continue;
        WP_CLR(s_wp_ok, p);
        if (gen) {
            AcquireSRWLockExclusive(&s_ww_lock);
            ++s_gen, ww_new(p);
            ReleaseSRWLockExclusive(&s_ww_lock);
        }
        wp_new(p);
        {
            DWORD old;
            VirtualProtect(tc_base + ((size_t)p << 12), 0x1000u, PAGE_READWRITE, &old);
        }
        WP_CLR(s_wp_ro, p);
    }
}

static LONG WINAPI wp_fault(EXCEPTION_POINTERS *e)
{
    u64 at;
    u32 p;
    MEMORY_BASIC_INFORMATION mi;
    LONG r = EXCEPTION_CONTINUE_SEARCH;
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || e->ExceptionRecord->NumberParameters < 2 || e->ExceptionRecord->ExceptionInformation[0] != 1) return r;
    at = (u64)e->ExceptionRecord->ExceptionInformation[1];
    if (at < (u64)tc_base || at >= (u64)tc_base + 0x100000000ull) return r;
    p = (u32)((at - (u64)tc_base) >> 12);
    AcquireSRWLockExclusive(&s_wp_lock);
    if (WP_BIT(s_wp_ro, p)) {
        if (s_wp_faults[p] < 255u) s_wp_faults[p]++;
        wp_open(p, p, 1);
        InterlockedIncrement64(&s_wps[2]);
        r = EXCEPTION_CONTINUE_EXECUTION;
    } else if (VirtualQuery((void *)at, &mi, sizeof mi) && mi.State == MEM_COMMIT && mi.Protect == PAGE_READWRITE && s_wp_frame[p]) {
        r = EXCEPTION_CONTINUE_EXECUTION;   /* made writable again between the fault and here (a protection undone): the write runs now */
    }
    ReleaseSRWLockExclusive(&s_wp_lock);
    return r;
}

static void wp_try(u32 p0, u32 p1)   /* after write watch answered p0..p1: protect it when every page there has been quiet long enough */
{
    u32 f = xb_frame_number(), p, q;
    if (!s_wp || s_wp_io) return;
#ifdef XB_LOW_VIRTUAL_SIZE
    if (p0 < ((0x10000u + XB_LOW_VIRTUAL_SIZE + 0xFFFu) >> 12)) return;
#endif
    for (p = p0; p <= p1; p++)
        if (s_wgen[p] == ~0ull) return;
        else if (!WP_BIT(s_wp_ok, p) && (f - s_wp_frame[p] < (2u << (s_wp_faults[p] < 7u ? s_wp_faults[p] : 7u)) || !WP_BIT(s_page_bits, p))) return;
    AcquireSRWLockExclusive(&s_wp_lock);
    for (p = p0; p <= p1 && !s_wp_io; p = q) {
        DWORD old;
        ULONG_PTR count = 1;
        DWORD gran;
        PVOID one;
        if (WP_BIT(s_wp_ok, p)) { q = p + 1; continue; }
        for (q = p; q <= p1 && !WP_BIT(s_wp_ok, q); q++) WP_SET(s_wp_ro, q);
        if (!VirtualProtect(tc_base + ((size_t)p << 12), (size_t)(q - p) << 12, PAGE_READONLY, &old)) { wp_open(p, q - 1u, 0); continue; }
        if (GetWriteWatch(0, tc_base + ((size_t)p << 12), (size_t)(q - p) << 12, &one, &count, &gran) || count) {
            wp_open(p, q - 1u, 0);   /* written since write watch's answer: as before, the next ask collects it */
            InterlockedIncrement64(&s_wps[4]);
            continue;
        }
        for (u32 k = p; k < q; k++) WP_SET(s_wp_ok, k);
        InterlockedAdd64(&s_wps[3], q - p);
    }
    ReleaseSRWLockExclusive(&s_wp_lock);
}

static void wp_stats(void)
{
    static u32 said = ~0u;
    u32 f = xb_frame_number();
    if (!s_wp_stats || f % 100u || said == f) return;
    said = f;
    port_log("hash bytes to frame %u: small %lld, big kept miss %lld, big untracked %lld; big misses %lld over %lld pages, %lld of them written; hot ranges hashed unasked %lld (%lld bytes); asks from small ranges %lld, from index ranges %lld\n", f,
             xb_hash_stats[0], xb_hash_stats[1], xb_hash_stats[2], xb_hash_stats[3], xb_hash_stats[4], xb_hash_stats[5], xb_hash_stats[6], xb_hash_stats[7], xb_hash_stats[28], xb_hash_stats[29]);
    port_log("hash miss bytes to frame %u (geometry keys new <16K <64K <256K <1M more, then repeat; then other): %lld %lld %lld %lld %lld | %lld %lld %lld %lld %lld || %lld %lld %lld %lld %lld | %lld %lld %lld %lld %lld\n", f,
             xb_hash_stats[8], xb_hash_stats[9], xb_hash_stats[10], xb_hash_stats[11], xb_hash_stats[12], xb_hash_stats[13], xb_hash_stats[14], xb_hash_stats[15], xb_hash_stats[16], xb_hash_stats[17],
             xb_hash_stats[18], xb_hash_stats[19], xb_hash_stats[20], xb_hash_stats[21], xb_hash_stats[22], xb_hash_stats[23], xb_hash_stats[24], xb_hash_stats[25], xb_hash_stats[26], xb_hash_stats[27]);
    port_log("ww protect at frame %u (XB_WW_PROTECT %d): %lld answers without a kernel call, %lld with one; %lld faults, %lld pages protected, %lld runs undone, %lld host writes\n", f, s_wp,
             s_wps[0], s_wps[1], s_wps[2], s_wps[3], s_wps[4], s_wps[5]);
}

/* Around a kernel-mode write into guest memory a..a+n-1 (begin 1, then 0 after it): the pages writable and new, nothing protected meanwhile */
void xb_mem_host_write(u32 a, u32 n, int begin)
{
    if (!s_wp) return;
    if (!begin) { InterlockedDecrement(&s_wp_io); return; }
    InterlockedIncrement(&s_wp_io);
    InterlockedIncrement64(&s_wps[5]);
    a = tc_port_address(a);   /* the page the kernel writes, whichever address the game named it by */
    if (!n || (u64)a + n > 0x100000000ull) return;
    AcquireSRWLockExclusive(&s_wp_lock);
    wp_open(a >> 12, (u32)(((u64)a + n - 1u) >> 12), 1);
    ReleaseSRWLockExclusive(&s_wp_lock);
}

/* An overlapped receive into a..a+n-1: the kernel writes when it completes, seen by neither a fault nor, for sure, write watch. Those pages are writable
 * from now on and their generation is ~0, so a range that touches one is hashed at every ask */
void xb_mem_host_async(u32 a, u32 n)
{
    static int said;
    u32 p0, p1;
    a = tc_port_address(a);
    if (!s_ww || !n || (u64)a + n > 0x100000000ull) return;
    p0 = a >> 12, p1 = (u32)(((u64)a + n - 1u) >> 12);
    AcquireSRWLockExclusive(&s_ww_lock);
    for (u32 p = p0; p <= p1; p++) s_wgen[p] = ~0ull;
    ReleaseSRWLockExclusive(&s_ww_lock);
    if (s_wp) {
        AcquireSRWLockExclusive(&s_wp_lock);
        wp_open(p0, p1, 0);
        ReleaseSRWLockExclusive(&s_wp_lock);
    }
    if (!said++) port_log("guest memory: an overlapped receive into %08x (%u bytes); such pages are hashed at every ask from now on\n", a, n);
}

static void wp_commit(u32 lo, u32 size)   /* commit and decommit: those pages out of the set */
{
    if (!s_wp || !size) return;
    AcquireSRWLockExclusive(&s_wp_lock);
    /* A page protected since VirtualAlloc made it writable is opened, not just forgotten: its next write would be taken for a fault */
    wp_open(lo >> 12, (u32)(((u64)lo + size - 1u) >> 12), 0);
    for (u32 p = lo >> 12; p <= (u32)(((u64)lo + size - 1u) >> 12); p++) WP_CLR(s_wp_ok, p), WP_CLR(s_wp_ro, p), wp_new(p);
    ReleaseSRWLockExclusive(&s_wp_lock);
}

static void wp_init(void)
{
    const char *e = getenv("XB_WW_PROTECT"), *s = getenv("XB_WW_STATS");
    s_wp_stats = s && s[0] == '1';
    if ((e && e[0] == '0') || !s_ww) return;
    s_wp_frame = (u32 *)VirtualAlloc(NULL, (0x100000000ull >> 12) * 5u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!s_wp_frame) return;
    s_wp_faults = (u8 *)(s_wp_frame + (0x100000000ull >> 12));
    AddVectoredExceptionHandler(1, wp_fault);   /* ahead of on_fault, registered before it */
    s_wp = 1;
    port_log("guest memory: unwritten ranges protected, answered without a kernel call (XB_WW_PROTECT)\n");
}

int xb_mem_protect_on(void) { return s_wp; }
int xb_mem_stats_on(void) { return s_wp_stats; }
volatile long long xb_hash_stats[32];   /* XB_WW_STATS: bytes hashed small, big kept miss, big untracked; big misses; their pages; their pages written since */
u32 xb_mem_pages_after(u32 a, u32 n, u64 gen)   /* XB_WW_STATS: pages of a..a+n-1 written after generation gen */
{
    u32 c = 0;
    if (!n || (u64)a + n > 0x100000000ull) return 0;
    for (u32 p = a >> 12; p <= (u32)(((u64)a + n - 1u) >> 12); p++) c += s_wgen[p] > gen;
    return c;
}

/* Off the kernel: a range whose every page is trusted, its write generation; else ~0 (ask xb_mem_write_gen) */
u64 xb_mem_write_gen_quiet(u32 a, u32 n, u64 *now)
{
    u32 p0 = a >> 12, p1;
    u64 top;
    if (!s_wp || !n || (u64)a + n > 0x100000000ull) return ~0ull;
    p1 = (u32)(((u64)a + n - 1u) >> 12);
    if (p1 - p0 >= XB_WW_PAGES || !wp_all_ok(p0, p1)) return ~0ull;
    AcquireSRWLockShared(&s_ww_lock);
    top = ww_top(p0, p1);
    *now = s_gen;
    ReleaseSRWLockShared(&s_ww_lock);
    InterlockedIncrement64(&s_wps[0]);
    return top;
}
