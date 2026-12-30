/* One second between Swap checkpoints. Keep the latest version of each
 * written page and only displaced versions in the bounded undo chain.
 * No initial 160 MiB scan: allocation starts zero and watched at boot.
 */
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "xbp_rewind_internal.h"
#include "base.h"
#include "present.h"
#include "session.h"
#include "rewind.h"
#include "rewind_preview.h"
#include "xbp_d3d_written.h"
#include "xbp_native_c.h"

const char *host_online_locked(void);
extern const ConsoleScrubOps xbp_scrub_ops; /* xbp_rewind_preview.c */
#define PAGE_BYTES 4096u
#define PAGES ((2u * XBP_RAM_SIZE + RW_MMIO_SIZE) / PAGE_BYTES)

typedef struct Page {
    struct Page *next;
    u8 data[PAGE_BYTES];
} Page;
typedef struct Change {
    unsigned index;
    Page *previous;
} Change;
typedef struct Checkpoint {
    RwState state;
    Change *changes;
    unsigned count, capacity, frame, ordinal;
    u64 ms;
} Checkpoint;
static Checkpoint ring[RW_SLOTS];
static Page *latest[PAGES], *pool;
static void *addresses[PAGES];
static u32 ww_since[3]; /* --xbox-write-watch on: the shared generation each region was last harvested at */
static u8 *region[3];
static const unsigned sizes[] = {XBP_RAM_SIZE, XBP_RAM_SIZE, RW_MMIO_SIZE};
static unsigned first, used, pooled, pages;
size_t rw_journal_bytes;
static volatile LONG request, available;
static int full_baseline;
int rw_enabled;
static unsigned test_start, phase, test_count;
static u64 next_ms;

static void release_page(Page *p)
{
    if (!p) return;
    if (pooled >= 2048) { free(p); --pages; }
    else p->next = pool, pool = p, ++pooled;
}

static void drop_state(unsigned slot)
{
    rw_thread_drop(slot);
    rw_gpu_drop(slot);
    rw_query_drop(slot);
    rw_blocks_drop(slot);
    free(ring[slot].state.data);
    memset(&ring[slot].state, 0, sizeof(RwState));
}

static void drop(unsigned slot)
{
    Checkpoint *c = &ring[slot];
    for (unsigned i = 0; i < c->count; ++i) release_page(c->changes[i].previous);
    drop_state(slot);
    rw_hdd_drop(slot);
    free(c->changes);
    memset(c, 0, sizeof *c);
}

void rw_barrier(void)
{
    if (!rw_enabled) return;
    if (g_scrub_replaying) { rewind_preview_fail("the replay left the recorded run"); return; }
    InterlockedExchange(&available, 0);
    InterlockedExchange(&request, 0);
    while (used) drop((first + --used) % RW_SLOTS);
    next_ms = 0;
    test_count = 0;
}

/* Fibers, disk states and online relaunch still need tracking when
 * gameplay rewind is off. Release only the interactive history. */
static void clear_history(void)
{
    rw_barrier();
    for (unsigned i = 0; i < PAGES; ++i) {
        free(latest[i]);
        latest[i] = NULL;
    }
    while (pool) {
        Page *p = pool;
        pool = p->next;
        free(p);
    }
    pooled = pages = 0;
    full_baseline = 1;
}

void xbp_rewind_shutdown(void)
{
    if (!rw_enabled) return;
    clear_history();
    rw_enabled = 0;
}

static int recording(void) { return test_start || rewind_enabled(); }

static int allowed(void)
{
    return !session_replaying() && !host_online_locked() &&
           (!host_fixed_clock() || ((test_start || xbp_state_test) && g_gfx.headless && xbp_deterministic_clock));
}

static int init_tracking(void)
{
#ifndef RW_FIBERS
    return 0;
#else
    if (!xbp_mem || (test_start && !g_gfx.headless)) return 0;
    if (rw_enabled) return 1;
    region[0] = xbp_mem;
    region[1] = xbp_vm;
    region[2] = xbp_mmio;
    phase = 0;
    rw_enabled = 1;
    console_scrub_ops = &xbp_scrub_ops;
    return 1;
#endif
}

int xbp_rewind_init(void) { return allowed() && init_tracking(); }

int xbp_relaunch_enable(void)
{
    if (!init_tracking()) return 0;
    xbp_state_active = -1;
    return 1;
}

int xbp_rewind_step_back(int seconds)
{
    if (!recording() || seconds < 1 || seconds > REWIND_SECONDS || seconds > InterlockedCompareExchange(&available, 0, 0)) return 0;
    unsigned age = (unsigned)seconds;
    while (age < used && !ring[(first + used - 1 - age) % RW_SLOTS].state.data) ++age;
    return age < used && InterlockedCompareExchange(&request, (LONG)age + 1, 0) == 0;
}

/* A selection can land on the newest checkpoint. Encode distance + 1
 * so even that partial second can be discarded. */
u32 rw_seek(u32 vb, int queue)
{
    if (!recording()) return 0;
    for (unsigned age = 0; age < used; ++age) {
        Checkpoint *c = &ring[(first + used - 1 - age) % RW_SLOTS];
        if (c->frame > vb || !c->state.data) continue;
        if (queue && InterlockedCompareExchange(&request, (LONG)age + 1, 0)) return 0;
        return c->frame;
    }
    return 0;
}

void rw_bytes(RwState *s, void *address, size_t bytes)
{
    if (s->failed) return;
    size_t end = s->pos + bytes;
    if (end > s->capacity) {
        if (s->load) { s->failed = 1; return; }
        size_t capacity = end + (512u << 10);
        if (capacity > rewind_budget()) { s->failed = 1; return; }
        u8 *data = (u8 *)realloc(s->data, capacity);
        if (!data) { s->failed = 1; return; }
        s->capacity = capacity;
        s->data = data;
    }
    if (s->load) memcpy(address, s->data + s->pos, bytes);
    else memcpy(s->data + s->pos, address, bytes);
    s->pos = end;
}

int rw_transfer(RwState *s, int load)
{
    s->pos = 0;
    s->failed = 0;
    s->load = load;
    rw_memory(s); rw_sync(s); rw_kernel(s); rw_apc(s); rw_disc(s); rw_io(s);
    rw_call(s); rw_cpu(s); rw_jumps(s); rw_hle(s);
    rw_device(s); rw_res(s); rw_state(s); rw_push(s); rw_vertices(s);
    rw_overlay(s); rw_draw(s); rw_shaders(s); rw_blocks(s); rw_query(s);
    rw_gpu(s); rw_audio(s); rw_threads(s); rw_main(s);
#ifdef XBP_NATIVE_C
    if (load) xbp_native_c_reset(); /* native C's own statics are not in the state */
#endif
    return !s->failed;
}

static int record_page(Checkpoint *c, unsigned index, const u8 *src)
{
    Page *old = latest[index];
    static const u8 zero[PAGE_BYTES] = {0};
    if (!memcmp(old ? old->data : zero, src, PAGE_BYTES)) return 1;
    if (c && c->count == c->capacity) {
        unsigned cap = c->capacity + 512u;
        Change *v = (Change *)realloc(c->changes, cap * sizeof *v);
        if (!v) return 0;
        c->changes = v;
        c->capacity = cap;
    }
    Page *p = pool;
    if (p) pool = p->next, --pooled;
    else if ((p = (Page *)malloc(sizeof *p)) == NULL) return 0;
    else ++pages;
    memcpy(p->data, src, PAGE_BYTES);
    if (c) c->changes[c->count++] = (Change){index, old};
    else release_page(old);
    latest[index] = p;
    return 1;
}

static void recover_page(unsigned index, u8 *dst)
{
    if (latest[index]) memcpy(dst, latest[index]->data, PAGE_BYTES);
    else memset(dst, 0, PAGE_BYTES);
}

/* Also discard partial writes since the last checkpoint on rewind. */
static int harvest(Checkpoint *c, int undo, unsigned *dirty)
{
    for (unsigned b = 0; b < 3; ++b) {
        ULONG granularity = 0;
        ULONG_PTR count = sizes[b] / PAGE_BYTES;
        size_t listed = count;
        int shared = xbp_ww_since(region[b], sizes[b], &ww_since[b], addresses, &listed);
        if (shared > 0) return 0;
        if (!shared) count = listed;
        else if (GetWriteWatch(WRITE_WATCH_FLAG_RESET, region[b], sizes[b], addresses, &count, &granularity) ||
                 granularity != PAGE_BYTES) return 0;
        *dirty += (unsigned)count;
        if (full_baseline) count = sizes[b] / PAGE_BYTES;
        for (unsigned i = 0; i < count; ++i) {
            u8 *p = full_baseline ? region[b] + i * PAGE_BYTES : (u8 *)addresses[i];
            unsigned k = (b * XBP_RAM_SIZE + (unsigned)(p - region[b])) / PAGE_BYTES;
            if (undo) recover_page(k, p);
            else if (!record_page(c, k, p)) return 0;
        }
    }
    full_baseline = 0;
    return 1;
}

void rw_rebase(void) { rw_barrier(); full_baseline = 1; }

static void publish(void)
{
    InterlockedExchange(&available, used ? (LONG)used - 1 : 0);
}

static u64 retained(void)
{
    u64 bytes = (u64)pages * sizeof(Page) + rw_journal_bytes;
    for (unsigned i = 0; i < used; ++i) {
        Checkpoint *c = &ring[(first + i) % RW_SLOTS];
        bytes += c->state.capacity + c->state.extra + c->capacity * sizeof(Change);
    }
    return bytes;
}

static void evict(void)
{
    drop(first);
    first = (first + 1) % RW_SLOTS;
    if (--used) {
        /* No undo link from the new baseline to the evicted checkpoint. */
        Checkpoint *c = &ring[first];
        while (c->count) release_page(c->changes[--c->count].previous);
        free(c->changes);
        c->changes = NULL;
        c->capacity = 0;
    }
    publish();
}

int rw_make_room(size_t bytes)
{
    size_t limit = rewind_budget();
    /* An undo link spans one second even when its restart state has
     * been thinned. The oldest link must always be restorable. */
    while (used > 1 && !ring[first].state.data) evict();
    while (retained() + bytes > limit) {
        if (pool) {
            Page *p = pool;
            pool = p->next;
            free(p);
            --pooled;
            --pages;
        } else if (used > 1) {
            do evict(); while (used > 1 && !ring[first].state.data);
        } else return 0;
    }
    return 1;
}

static void restore(unsigned seconds)
{
    unsigned dirty = 0, from = xbp_frame_number();
    if (!harvest(NULL, 1, &dirty)) xbp_stop("rewind", "lost dirty page tracking", from);
    while (seconds--) {
        unsigned slot = (first + --used) % RW_SLOTS;
        Checkpoint *c = &ring[slot];
        if (!rw_hdd_undo(slot)) xbp_stop("rewind", "scratch undo failed", from);
        for (unsigned i = 0; i < c->count; ++i) {
            Change *r = &c->changes[i];
            unsigned off = r->index * PAGE_BYTES;
            release_page(latest[r->index]);
            latest[r->index] = r->previous;
            r->previous = NULL;
            u8 *dst = region[off / XBP_RAM_SIZE] + off % XBP_RAM_SIZE;
            xbp_dirty(dst, PAGE_BYTES); recover_page(r->index, dst);
        }
        drop(slot);
    }
    Checkpoint *target = &ring[(first + used - 1) % RW_SLOTS];
    if (!rw_hdd_undo(target->state.slot) || !rw_transfer(&target->state, 1) || !rw_hdd_restore(target->state.slot))
        xbp_stop("rewind", "could not restore checkpoint", target->frame);
    for (unsigned b = 0; b < 3; ++b)
        if (xbp_ww_since(region[b], sizes[b], &ww_since[b], NULL, NULL) < 0 && ResetWriteWatch(region[b], sizes[b]))
            xbp_stop("rewind", "write watch reset failed", b);
    next_ms = target->ms + 1000;
    port_log("rewind: restored %u -> %u, %u intervals left\n", from, target->frame, used - 1);
    publish();
}

static int capture(void)
{
    LARGE_INTEGER start, end, freq;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);
    unsigned dirty = 0, slot = (first + used) % RW_SLOTS;
    Checkpoint *c = &ring[slot];
    if (used == RW_SLOTS) evict();
    c->ordinal = used ? ring[(first + used - 1) % RW_SLOTS].ordinal + 1 : 0;
    c->state.slot = slot;
    c->frame = xbp_frame_number();
    c->ms = rw_clock_ms();
    if (!rw_transfer(&c->state, 0) || !rw_hdd_capture(slot) || !harvest(used ? c : NULL, 0, &dirty)) {
        port_log("rewind: incomplete checkpoint at %u, history cleared\n", c->frame);
        drop(slot);
        rw_barrier();
        full_baseline = 1;
        return 0;
    }
    ++used;
    /* Retain every recent second, then even ordinals. Drop only the
     * restart payload: restoring through this link still undoes RAM
     * and scratch writes. Ordinals stay stable across wrap and rewind. */
    for (unsigned i = 0; i + REWIND_RECENT_SECONDS + 1 < used; ++i) {
        unsigned older = (first + i) % RW_SLOTS;
        if ((ring[older].ordinal & 1u) && ring[older].state.data) drop_state(older);
    }
    if (!rw_make_room(0)) {
        /* A small user cap may not even cover the current page mirror. */
        clear_history();
        next_ms = rw_clock_ms() + 1000;
        return 0;
    }
    publish();
    next_ms = c->ms + 1000;
    QueryPerformanceCounter(&end);
    if (test_start)
        port_log("rewind: frame=%u ms=%llu dirty=%u MiB=%.8f changed=%u state=%zu capture_ms=%.3f\n",
                 c->frame, c->ms, dirty, dirty / 256.0, c->count, c->state.pos,
                 1000.0 * (double)(end.QuadPart - start.QuadPart) / (double)freq.QuadPart);
    return 1;
}
#include "xbp_rewind_walk.h"
#include "xbp_rewind_proof.h"

void xbp_rewind_tick(void)
{
    if (rw_enabled && (g_scrub_replaying || rewind_preview_pending())) { rw_park(); return; }
    if (!rw_enabled || (test_start && xbp_frame_number() < test_start)) return;
    if (!recording()) {
        if (used || pages || request) clear_history();
        return;
    }
    static u32 width, height;
    if (!allowed() || rw_hdd_busy()) { rw_barrier(); return; }
    if (width != g_gfx.frame_w || height != g_gfx.frame_h) {
        rw_barrier();
        width = g_gfx.frame_w;
        height = g_gfx.frame_h;
    }
    if (request || rw_clock_ms() >= next_ms) rw_park();
}
