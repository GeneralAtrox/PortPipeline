/* Included by xb_mem.c for its guest memory map and commit routines. */
static SRWLOCK s_alloc_lock = SRWLOCK_INIT;

/* Guest virtual memory is handed out in order from 0x20000000: the game never sees where, only that the range is its own. */
u32 xb_alloc(u32 size)
{
    u32 at;
    size = (size + 0xFFFFu) & ~0xFFFFu;
    AcquireSRWLockExclusive(&s_alloc_lock);
    at = (s_next + 0xFFFFu) & ~0xFFFFu;
    if (at + size <= XB_LINE_SMALL_END) {
        if (!commit(at, size)) xb_stop("out_of_memory", "guest virtual memory", size);
        s_next = at + size;
        s_kit_small += size;
        s_kit_n++;
    } else {   /* the kit's own memory, never given to the game's heap, may go on in the 64 KB-page line */
        at = (s_next_large + 0xFFFFu) & ~0xFFFFu;
        if (at + size > XB_LINE_LARGE_END || !commit(at, size)) xb_stop("out_of_memory", "guest virtual memory", size);
        s_next_large = at + size;
    }
    ReleaseSRWLockExclusive(&s_alloc_lock);
    return at;
}

/* The game's own blocks (NtAllocateVirtualMemory's regions, MmAllocatePhysicalMemoryEx's blocks) are kept so the frees can give them back: a freed block
 * is zeroed and handed out again, first fit. Too Human loads and frees for thousands of frames; with nothing reused its blocks passed 0x40000000, which
 * its heap (8281f3e0) takes for the console's 64 KB-page range, and it faulted at frame 2688. Kept committed, so a stale read still reads zero */
typedef struct { u32 at, size; } XbSpan;
static XbSpan s_live[32768], s_free[8192];
static unsigned s_live_n, s_free_n;

static u32 alloc_in(u32 size, u32 align, int large)
{
    u32 at = 0, end, lo = large ? XB_LINE_LARGE_START : 0x20000000u, hi = large ? XB_LINE_LARGE_END : XB_LINE_SMALL_END, *next = large ? &s_next_large : &s_next;
    unsigned i;
    size = (size + 0xFFFu) & ~0xFFFu;
    if (align < 0x1000u) align = 0x1000u;
    AcquireSRWLockExclusive(&s_alloc_lock);
    for (i = 0; i < s_free_n && !at; i++) {
        u32 a0 = (s_free[i].at + align - 1) & ~(align - 1);
        end = s_free[i].at + s_free[i].size;
        if (a0 < s_free[i].at || a0 + size > end || s_free[i].at < lo || end > hi) continue;   /* a freed block is reused only in its own line */
        at = a0;
        if (a0 + size < end && a0 > s_free[i].at && s_free_n < sizeof s_free / sizeof *s_free) {
            s_free[s_free_n].at = a0 + size, s_free[s_free_n].size = end - (a0 + size), s_free_n++;
            s_free[i].size = a0 - s_free[i].at;
        } else if (a0 > s_free[i].at)
            s_free[i].size = a0 - s_free[i].at;                     /* the tail past the block is lost when the list is full */
        else if (a0 + size < end)
            s_free[i].at = a0 + size, s_free[i].size = end - (a0 + size);
        else
            s_free[i] = s_free[--s_free_n];
    }
    if (!at) {
        at = (*next + align - 1) & ~(align - 1);
        if (at + size > hi || !commit(at, size)) {
            u32 tot = 0, big = 0, live = 0;
            for (i = 0; i < s_free_n; i++)
                if (s_free[i].at >= lo && s_free[i].at < hi) tot += s_free[i].size, big = s_free[i].size > big ? s_free[i].size : big;
            for (i = 0; i < s_live_n; i++)
                if (s_live[i].at >= lo && s_live[i].at < hi) live += s_live[i].size;
            port_log("memory census at the stop: the game's live blocks %u KB, the kit's own memory %u KB in the 4 KB-page line, request %u KB align %x\n", live >> 10, s_kit_small >> 10, size >> 10, align);
            port_log("memory line %08x..%08x: next %08x, %u spans free holding %u KB (largest %u KB), %u blocks live of %u kept\n", lo, hi, *next,
                     s_free_n, tot >> 10, big >> 10, s_live_n, (unsigned)(sizeof s_live / sizeof *s_live));
            xb_stop("out_of_memory", large ? "guest 64 KB-page memory" : "guest 4 KB-page memory (below 0x40000000)", size);
        }
        *next = at + size;
    }
    if (s_live_n < sizeof s_live / sizeof *s_live) s_live[s_live_n].at = at, s_live[s_live_n].size = size, s_live_n++;
    else s_untracked_n++, s_untracked += size;
    ReleaseSRWLockExclusive(&s_alloc_lock);
    return at;
}

u32 xb_alloc_block(u32 size, u32 align) { return alloc_in(size, align, 0); }
u32 xb_alloc_block_large(u32 size, u32 align) { return alloc_in(size, align, 1); }

/* The console's kernel keeps memory by the page: NtFreeVirtualMemory (MEM_RELEASE, export 220), MmFreePhysicalMemory (189) and
 * NtFreeEncryptedMemory (651) make a region's pages free, and NtAllocateVirtualMemory (204) and MmAllocatePhysicalMemoryEx (186) take any run of
 * free pages, whoever freed its neighbours. So a freed span joins the free spans it touches, in its own line, and one that reaches the line's next
 * address gives it back there. Xenia, read for behaviour only, does the same (BaseHeap::Release puts the pages back in its free-run tracker,
 * joined with the runs beside them). Kept apart, Too Human's level loads cut the line into pieces too small for its 3 MB blocks and it stopped
 * out of memory in the opening (MAGNUS h5, vertical blank 2118, 2026-11-09). XB_MEM_FREE=split selects the old way: each span kept on its own */
static void free_span(u32 at, u32 size)
{
    static int split = -1;
    int small = at < XB_LINE_SMALL_END;
    u32 e = at + size, *next = small ? &s_next : &s_next_large;
    unsigned j;
    if (split < 0) {
        const char *v = getenv("XB_MEM_FREE");
        split = v && !strcmp(v, "split");
        if (split) port_log("memory: XB_MEM_FREE=split, freed spans are kept apart (the old way)\n");
    }
    for (j = 0; j < s_free_n && !split;) {
        XbSpan f = s_free[j];
        if ((f.at < XB_LINE_SMALL_END) == small && (f.at + f.size == at || f.at == e)) {
            if (f.at == e) e += f.size; else at = f.at;
            s_free[j] = s_free[--s_free_n];
            j = 0;
        } else
            j++;
    }
    if (e == *next && !split) *next = at;   /* still committed and zeroed: handed out again from the line */
    else if (s_free_n < sizeof s_free / sizeof *s_free) s_free[s_free_n].at = at, s_free[s_free_n].size = e - at, s_free_n++;
    else s_lost_n++, s_lost += e - at;
}

/* XB_MEMLOG=<frames>: every that many frames, one line per memory line saying where its memory is: the line's next address, the game's live blocks, the
 * free spans (and the largest, which is what a big request needs), the kit's own never-freed memory, and the three ways memory is lost for good. Which of
 * them grows is the cause of an out-of-memory stop long before the stop's own census */
static void mem_census(unsigned frame)
{
    static int every = -1;
    unsigned i, l;
    if (every < 0) {
        const char *v = getenv("XB_MEMLOG");
        every = v ? atoi(v) : 0;
    }
    if (every <= 0 || frame % (unsigned)every) return;
    AcquireSRWLockShared(&s_alloc_lock);
    for (l = 0; l < 2; l++) {
        u32 lo = l ? XB_LINE_LARGE_START : 0x20000000u, hi = l ? XB_LINE_LARGE_END : XB_LINE_SMALL_END, live = 0, tot = 0, big = 0, ln = 0, fn = 0;
        for (i = 0; i < s_live_n; i++)
            if (s_live[i].at >= lo && s_live[i].at < hi) live += s_live[i].size, ln++;
        for (i = 0; i < s_free_n; i++)
            if (s_free[i].at >= lo && s_free[i].at < hi) tot += s_free[i].size, fn++, big = s_free[i].size > big ? s_free[i].size : big;
        port_log("memlog frame %u line %08x: next %08x (%u KB used), live %u blocks %u KB, free %u spans %u KB largest %u KB, kit %u calls %u KB, untracked %u blocks %u KB, lost %u spans %u KB, unknown frees %u\n",
                 frame, lo, l ? s_next_large : s_next, ((l ? s_next_large : s_next) - lo) >> 10, ln, live >> 10, fn, tot >> 10, big >> 10,
                 l ? 0 : s_kit_n, l ? 0 : s_kit_small >> 10, s_untracked_n, s_untracked >> 10, s_lost_n, s_lost >> 10, s_unknown_free_n);
    }
    ReleaseSRWLockShared(&s_alloc_lock);
}

u32 xb_block_size(u32 at)
{
    u32 size = 0;
    unsigned i;
    AcquireSRWLockShared(&s_alloc_lock);
    for (i = s_live_n; i-- > 0;)
        if (s_live[i].at == at) { size = s_live[i].size; break; }
    ReleaseSRWLockShared(&s_alloc_lock);
    return size;
}

/* The size of the block given back, 0 when xb_alloc_block did not make it there (it stays) */
u32 xb_free_block(u32 at)
{
    u32 size = 0;
    unsigned i;
    AcquireSRWLockExclusive(&s_alloc_lock);
    for (i = s_live_n; i-- > 0;)
        if (s_live[i].at == at) {
            size = s_live[i].size;
            s_live[i] = s_live[--s_live_n];
            memset(tc_base + at, 0, size);
            free_span(at, size);
            break;
        }
    if (!size) s_unknown_free_n++;
    ReleaseSRWLockExclusive(&s_alloc_lock);
    return size;
}

/* At a stop: every run of at least 256 bytes of one repeated word in the memory handed out (Too Human's "0000" fill,
 * 0x30303030, where pointers should be), with the recent file reads that landed on each. Sixteen runs at most */
void xb_scan_fill(u32 word)
{
    u32 at = 0x20000000u, top = s_next, run = 0, shown = 0, runs = 0, bytes = 0;
#ifdef XB_STOP_FILL
    if (!word) word = XB_STOP_FILL;
#endif
    if (!word) return;
    /* Only committed pages: the line has holes (a block's 64 KB rounding, line 190), and a read in one faulted inside the fault's own stop, whose
     * second stop then waited for ever (Too Human at 2560x1600 reached the watchdog instead of ending on its fault; MAGNUS, 2026-11-07) */
    u64 ok_to = 0;   /* where the committed stretch holding at ends */
    for (; at <= top; at += 4) {
        int in = at < top, hole = 0;
        if (in && at >= ok_to) {
            MEMORY_BASIC_INFORMATION m;
            if (!VirtualQuery(tc_base + at, &m, sizeof m)) break;
            ok_to = (u64)((u8 *)m.BaseAddress + m.RegionSize - tc_base);
            hole = m.State != MEM_COMMIT;
        }
        if (in && !hole && rd32(at) == word) { run += 4; continue; }
        if (run >= 256) {   /* a run ends at a different word, a hole or the top */
            runs++;
            bytes += run;
            if (shown++ < 16) {
                port_log("fill %08x: %08x + %x\n", word, at - run, run);
                xb_file_reads_over(at - run, at);
            }
        }
        run = 0;
        if (hole) {   /* on past the hole: the next pass reads at its end */
            at = (u32)(ok_to < top ? ok_to : top) - 4;
            ok_to = 0;
        }
    }
    port_log("fill %08x: %u runs of 256 bytes or more, %u bytes, in %08x..%08x\n", word, runs, bytes, 0x20000000u, top);
    if (runs) xb_threads_dump();   /* the fill was seen still growing during a stop: its writer is one of these */
}

/* A guest structure that the host does the work of (a critical section, an event) is a host object found by the structure's
 * guest address and its kind, which the size tells apart (a critical section 48 bytes, an event 8, a host texture 40): Too Human
 * frees a critical section and makes a surface header in its memory, and the texture found by that address was the section,
 * whose first word (made, 1) a resolve then copied from as a texture. Open addressing; 4096 live objects at most. */
void *xb_host_object(u64 key, unsigned size)
{
    /* Open addressing that grows at three quarters full. It was a fixed 4096 with no way out of the probe: nothing is ever removed, and Too Human's menu
     * makes its 4097th object (a texture, an event, a lock) about frame 120 to 180, after which the probe circled forever holding the lock and every thread
     * that made or looked up one stopped (MAGNUS, 2026-11-05: the render thread inside a draw at 829fcfc0, then inside SetDepthStencilSurface 8274ebf0).
     * The objects are allocated apart from the table, so a pointer handed out stays good when it grows */
    typedef struct { u64 key; unsigned size; void *obj; } Slot;
    static Slot *tab;
    static unsigned cap, used, bits;   /* cap is 1 << bits; the slot is the hash's top bits */
    static SRWLOCK lock = SRWLOCK_INIT;
    unsigned i;
    void *o;
    /* XB_HOST_OBJ_TLS (on by default, =0 off): a lookup this thread made before is answered from its own 256 slots, with no lock (the render thread waited on it
     * about 0.12 ms a frame, behind the workers' critical sections). Nothing is ever removed from the table, so a key and size found once
     * keep their object for the run. XB_HOST_OBJ_TLS_CHECK=1 still takes the table's answer and stops if the two differ */
    static int tls = -1, tls_check;
    static __declspec(thread) Slot t_hit[256];
    Slot *c = 0;
    if (tls < 0) tls_check = getenv("XB_HOST_OBJ_TLS_CHECK") != 0, tls = !(getenv("XB_HOST_OBJ_TLS") && getenv("XB_HOST_OBJ_TLS")[0] == '0');
    if (tls) {
        c = &t_hit[((((u32)key >> 2) ^ (u32)(key >> 32)) * 2654435761u) >> 24];
        if (c->obj && c->key == key && c->size == size && !tls_check) return c->obj;
    }
    AcquireSRWLockExclusive(&lock);
    if ((used + 1) * 4u > cap * 3u) {
        unsigned ncap = cap ? cap * 2u : 4096u, nbits = cap ? bits + 1u : 12u, k;
        Slot *n = (Slot *)calloc(ncap, sizeof *n);
        if (!n) xb_stop("host_object", "no memory for a larger table of host objects", ncap);
        for (k = 0; k < cap; k++)
            if (tab[k].obj) {
                u32 hash = ((u32)tab[k].key >> 2) ^ (u32)(tab[k].key >> 32);
                for (i = hash * 2654435761u >> (32u - nbits); n[i].obj; i = (i + 1u) & (ncap - 1u)) {}
                n[i] = tab[k];
            }
        free(tab);
        tab = n, cap = ncap, bits = nbits;
        if (ncap > 4096u) port_log("host objects: %u in use, table now %u\n", used, ncap);
    }
    u32 hash = ((u32)key >> 2) ^ (u32)(key >> 32);
    for (i = hash * 2654435761u >> (32u - bits); ; i = (i + 1u) & (cap - 1u)) {
        if (tab[i].obj && tab[i].key == key && tab[i].size == size) { o = tab[i].obj; break; }
        if (!tab[i].obj) {
            tab[i].key = key;
            tab[i].size = size;
            o = tab[i].obj = calloc(1, size);
            if (!o) xb_stop("host_object", "no memory for a host object", size);
            used++;
            break;
        }
    }
    ReleaseSRWLockExclusive(&lock);
    if (c) {
        if (tls_check && c->obj && c->key == key && c->size == size && c->obj != o) xb_stop("host_object", "XB_HOST_OBJ_TLS_CHECK: the thread's slot names another object", (u32)key);
        c->key = key, c->size = size, c->obj = o;
    }
    return o;
}
