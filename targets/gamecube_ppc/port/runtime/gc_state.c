/* Menu saves use the rewind manager at the exact XFB, independent of its
 * rolling history. Native fiber continuations and D3D objects must never be
 * read from a file. Rebuild those from boot on a cache miss, feeding back
 * the actual guest clock and controller observations, then verify both RAMs.
 * Nearest existing: gc_rewind.c retains only six in-process checkpoints. */
#include <windows.h>
#include <stdlib.h>
#include "gc_rewind_internal.h"
#include "gc_sim.h"
#include "gc_gx_fcap.h"
#include "frame_diag.h"
#include "save_state.h"
#include "session.h"
#include "port_addon.h"

void host_notice(const char *utf8);

enum { LIMIT = 512u << 20, RAM = GC_MEM1_SIZE + GC_ARAM_SIZE };
typedef struct {
    GcThreads *threads;
    GcGpu *gpu;
    void *rels;
    u8 *ram, *device;
    SessionCursor cursor;
} Machine;
typedef struct {
    u64 tb;
    u32 bytes, skipped;
} Position;
typedef struct {
    u8 *data;
    u32 capacity;
    Position pos;
} Tape;
typedef struct {
    u32 frame, addons, fixed;
    char mem[65], aram[65], tape[65];
} Mark;
static Machine boot, quick, rollback;
static Mark cached, target;
static Tape live, replay;
int gc_state_test;
enum { BOOT = 1, REQUEST, FINISH };
static int active, loading, failed, operation, restored;
static char identity[96];

static void release(Machine *p)
{
    gc_thread_release(p->threads);
    gc_gpu_release(p->gpu);
    gc_rel_release(p->rels);
    free(p->device);
    free(p->ram);
    memset(p, 0, sizeof *p);
}

static int capture(Machine *p)
{
    GcState state = {0};
    size_t bytes;
    gc_devices(&state);
    p->device = malloc(state.used);
    p->ram = malloc(RAM);
    p->threads = gc_thread_capture(&bytes);
    p->rels = gc_rel_capture();
    if (!p->device || !p->ram || !p->threads || !p->rels || !gc_gpu_capture(&p->gpu)) {
        release(p);
        return 0;
    }
    memcpy(p->ram, gc_mem1, GC_MEM1_SIZE);
    memcpy(p->ram + GC_MEM1_SIZE, gc_aram, GC_ARAM_SIZE);
    state.data = p->device;
    state.used = 0;
    gc_devices(&state);
    session_cursor(&p->cursor);
    return 1;
}

static int restore(Machine *p)
{
    GcState state = {p->device, 0, 1};
    if (!p->gpu || !gc_gpu_restore(p->gpu, p == &boot)) return 0;
    gc_rewind_barrier();
    memcpy(gc_mem1, p->ram, GC_MEM1_SIZE);
    memcpy(gc_aram, p->ram + GC_MEM1_SIZE, GC_ARAM_SIZE);
    gc_pages_mark(0, GC_MEM1_SIZE);
    gc_devices(&state);
    gc_rel_restore(p->rels);
    gc_thread_restore(p->threads);
    gc_ai_resync();
    gc_clock_reanchor();
    return 1;
}

int gc_state_busy(void) { return loading; }

/* Rewind the recording with the machine. No pointers go into a file. */
void gc_state_record(GcState *s)
{
    GC_FIELD(live.pos);
    GC_FIELD(failed);
}

static void append(const void *src, u32 size)
{
    if (failed) return;
    if (live.pos.bytes + size > live.capacity) {
        u32 cap = live.capacity ? live.capacity * 2u : 65536u;
        if (cap > LIMIT && live.capacity < LIMIT) cap = LIMIT;
        u8 *p = cap <= LIMIT ? realloc(live.data, cap) : NULL;
        if (!p) {
            failed = 1;
            port_log("gc state: clock recording full\n");
            return;
        }
        live.data = p;
        live.capacity = cap;
    }
    memcpy(live.data + live.pos.bytes, src, size);
    live.pos.bytes += size;
}

static int take(void *dst, u32 size)
{
    if (size > replay.capacity - replay.pos.bytes) return 0;
    memcpy(dst, replay.data + replay.pos.bytes, size);
    replay.pos.bytes += size;
    return 1;
}

static void put_number(u64 n)
{
    do {
        u8 byte = (u8)((n & 127u) | (n >= 128 ? 128 : 0));
        append(&byte, 1);
        n >>= 7;
    } while (n);
}

static u64 number(void)
{
    u64 n = 0;
    u8 byte;
    for (unsigned shift = 0; shift < 64 && take(&byte, 1); shift += 7) {
        n |= (u64)(byte & 127u) << shift;
        if (!(byte & 128u)) return n;
    }
    failed = 1;
    return 0;
}

/* An IRQ poll that sees no device deadline has no observable clock
 * value. Run-length encode those polls before each actual observation. */
int gc_state_poll_due(u64 deadline)
{
    if (loading) {
        if (!replay.pos.skipped) return 1;
        replay.pos.skipped--;
        return 0;
    }
    if ((s64)(gc_wall_time() - deadline) >= 0) return 1;
    if (active) live.pos.skipped++;
    return 0;
}

static void next_event(void)
{
    if (replay.pos.skipped) failed = 1;
    if (replay.pos.bytes < replay.capacity) replay.pos.skipped = (u32)number();
}

u64 gc_state_time(u64 tb)
{
    if (!active) return tb;
    if (loading) {
        replay.pos.tb += number();
        next_event();
        return failed ? (replay.pos.tb += 1024) : replay.pos.tb;
    }
    put_number(live.pos.skipped);
    live.pos.skipped = 0;
    put_number(tb - live.pos.tb);
    live.pos.tb = tb;
    return tb;
}

int gc_state_pad(u32 *hi, u32 *lo)
{
    if (!active) return 0;
    if (loading) {
        if (!take(hi, 4) || !take(lo, 4)) failed = 1;
        next_event();
        return 1;
    }
    put_number(live.pos.skipped);
    live.pos.skipped = 0;
    append(hi, 4);
    append(lo, 4);
    return 0;
}

static const char *id(void) { return identity; }

static int memory(Mark *m)
{
    return gx_sha256(gc_mem1, GC_MEM1_SIZE, m->mem) && gx_sha256(gc_aram, GC_ARAM_SIZE, m->aram);
}

static int save(SaveStateOut *out)
{
    Mark m = {0};
    Machine next = {0};
    m.frame = gc_frame_number();
    m.addons = port_addons_active_mask();
    m.fixed = (u32)(host_fixed_clock() || gc_rewind_test_clock);
    if (failed || !memory(&m) || !gx_sha256(live.data, live.pos.bytes, m.tape) ||
        !save_state_block(out, "GC-MARK", 1, &m, sizeof m) ||
        !save_state_block(out, "GC-INPUT", 1, live.data, live.pos.bytes)) return 0;
    /* A scene dump is a disk replay. Avoid stalling the frame for a
     * second RAM copy and GPU readback, and keep the player's quick slot. */
    if (save_state_file_status(NULL, NULL) == 0) {
        port_log("gc state: recorded dump XFB %u, %u input bytes, MEM1 %s\n", m.frame, live.pos.bytes, m.mem);
        return 1;
    }
    if (!capture(&next)) return 0;
    release(&quick);
    quick = next;
    cached = m;
    port_log("gc state: captured XFB %u, %u input bytes, MEM1 %s\n", m.frame, live.pos.bytes, m.mem);
    return 1;
}

static int load(const SaveStateIn *in)
{
    Mark m;
    u32 n;
    char hash[65];
    const u8 *data = save_state_find(in, "GC-MARK", 1, &n);
    if (!data || n != sizeof m) return 0;
    memcpy(&m, data, n);
    data = save_state_find(in, "GC-INPUT", 1, &n);
    if (!data || !m.frame || m.frame != save_state_vblank(in) || m.frame > n / 9u || n > LIMIT ||
        m.fixed != (u32)(host_fixed_clock() || gc_rewind_test_clock) || m.addons != port_addons_active_mask() ||
        !gx_sha256(data, n, hash) || memcmp(hash, m.tape, sizeof hash)) return 0;
    if (quick.ram && !memcmp(&m, &cached, sizeof m) && live.pos.bytes >= n &&
        !memcmp(live.data, data, n) && restore(&quick)) {
        restored = 1;
        session_truncate(&quick.cursor);
        frame_diag_truncate(m.frame);
        port_log("gc state: quick restore XFB %u\n", m.frame);
        return 1;
    }
    replay.data = malloc(n);
    if (!replay.data || !capture(&rollback) || !restore(&boot)) {
        release(&rollback);
        free(replay.data);
        replay = (Tape){0};
        return 0;
    }
    memcpy(replay.data, data, n);
    replay.capacity = n;
    next_event();
    target = m;
    gc_card_replay(1);
    loading = 1;
    port_log("gc state: reconstructing XFB %u from boot\n", target.frame);
    return 1;
}

static void finish(void)
{
    Mark m = {0};
    gc_card_replay(0);
    loading = 0;
    if (!failed && !replay.pos.skipped && replay.pos.bytes == replay.capacity && memory(&m) &&
        !memcmp(m.mem, target.mem, sizeof m.mem) && !memcmp(m.aram, target.aram, sizeof m.aram)) {
        free(live.data);
        live = replay;
        replay = (Tape){0};
        release(&quick);
        session_truncate(&boot.cursor);
        frame_diag_truncate(0);
        gc_clock_resume(live.pos.tb);
        gc_ai_resync();
        port_log("gc state: verified disk restore XFB %u, MEM1 %s ARAM %s\n", target.frame, m.mem, m.aram);
    } else {
        free(replay.data);
        replay = (Tape){0};
        if (!restore(&rollback)) gc_stop("state", "cannot restore previous timeline", target.frame);
        port_log("gc state: replay mismatch at XFB %u, rolled back\n", target.frame);
        host_notice("GameCube state did not match. Resumed previous game.");
    }
    release(&rollback);
}

static const SaveStateProvider provider = {id, save, load};

int gc_state_work(void)
{
    if (!operation) return 0;
    int op = operation;
    operation = 0;
    if (op == BOOT) active = capture(&boot);
    else if (op == REQUEST) {
        LARGE_INTEGER start, end;
        QueryPerformanceCounter(&start);
        if (!save_state_poll() && !host_fixed_clock() && !gc_rewind_test_clock) {
            QueryPerformanceCounter(&end);
            gc_clock_exclude(end.QuadPart - start.QuadPart);
        }
    }
    else finish();
    return 1;
}

void gc_state_begin(void)
{
    if (!gx_dev_ready()) return;
    operation = BOOT;
    gc_thread_park();
    if (active && !loading) {
        sprintf_s(identity, sizeof identity, "GameCube-%u-%.6s-%08x-%u", gc_sim_hz() == 144u ? 144u : gc_sim_steps(), gc_game_id, gc_entry, gc_fn_count);
        save_state_provider(&provider);
    }
}

int gc_state_tick(void)
{
    if (loading) {
        if (!failed && gc_frame_number() < target.frame) return 1;
        operation = FINISH;
    } else {
        if (!active || !save_state_pending) return 0;
        operation = REQUEST;
    }
    gc_thread_park();
    if (restored) { restored = 0; gc_rewind_proof(1); }
    return 1;
}

void gc_state_end(void)
{
    if (!active) return;
    save_state_provider(NULL);
    release(&boot);
    release(&quick);
    release(&rollback);
    free(live.data);
    free(replay.data);
    active = 0;
}
