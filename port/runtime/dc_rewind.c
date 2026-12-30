/* In-process Dreamcast checkpoints. The game parks on the way into a
 * vertical blank, before any pad, audio, interrupt or other task runs.
 * The base owns history, branching and the session cursor. A file slot can
 * pin a separate checkpoint for as long as its recording remains a prefix. */
#include <stdlib.h>
#include <string.h>
#include "pvr_int.h"
#include "dc_rewind.h"
#include "dc_net.h"
#include "netplay.h"
#include "dc_rewind_memory.h"
#include "dc_native_c.h"
#include "dc_host.h"
#include "sh4_context.h"
#include "platform.h"
#include "session.h"
#include "rewind.h"
#include "rewind_preview.h"
#include "rewind_limits.h"
#include "media/video.h"

extern u8 port_sq_hw[64];

typedef struct Snapshot {
    DcMemory *memory;
    DcStacks *stacks;
    Sh4Context cpu;
    PvrState pvr;
    u8 sq[64];
    u32 vb, frame, vbr, seed, depth, w, h;
    int framed;
    ID3D11Texture2D *picture;
    SessionCursor cursor;
    DcClock clock;
    u64 key, bytes, mean_delta;
    unsigned refs, generation;
} Snapshot;

static unsigned generation;
static u64 retained;
static Snapshot *latest, *pending, *slots[SAVE_STATE_SLOTS];
static int parked, have_slot, keep_history;
static const char *second_test;

/* Kamui can present inside the vertical blank interrupt. A presentation
 * polls the scrub UI, but does not invalidate earlier parked states. Only
 * enter the checkpoint manager outside the interrupt. */
static int history_valid(void)
{
    return !dc_maple_writing() && !gfx_movie_on() &&
           !pg_video_game_open() && !dc_video_busy();
}

static int safe(void) { return !port_in_vblank_task() && history_valid(); }

static void release(void *token)
{
    Snapshot *s = token;
    if (!s || --s->refs) return;
    if (s == latest) latest = NULL;
    if (s->picture) ID3D11Texture2D_Release(s->picture);
    dc_coro_release(s->stacks);
    dc_memory_release(s->memory);
    retained -= s->bytes;
    free(s);
}

static int picture(Snapshot *s)
{
    /* Kamui renders before waiting for the flip. Preserve that pending
     * image on the GPU. Never map or read it back on the capture path. */
    D3D11_TEXTURE2D_DESC desc;
    if (!g_gfx.frame) return 1;
    ID3D11Texture2D_GetDesc(g_gfx.frame, &desc);
    desc.BindFlags = desc.MiscFlags = 0;
    if (FAILED(g_gfx.dev->lpVtbl->CreateTexture2D(g_gfx.dev, &desc, NULL, &s->picture))) return 0;
    s->bytes = (u64)desc.Width * desc.Height * desc.SampleDesc.Count * 4;
    retained += s->bytes;
    s->w = desc.Width;
    s->h = desc.Height;
    g_gfx.ctx->lpVtbl->CopyResource(g_gfx.ctx, (ID3D11Resource *)s->picture, (ID3D11Resource *)g_gfx.frame);
    return 1;
}

static Snapshot *capture_now(u32 vb)
{
    if (!parked) return NULL; /* scene_dump_poll may also call rewind_tick */
    LARGE_INTEGER t0, t1, hz;
    QueryPerformanceCounter(&t0);
    u32 bytes = 0, stack = 0, held = dc_memory_bytes();
    Snapshot *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->refs = 1;
    s->vb = vb;
    s->generation = generation;
    if (host_fixed_clock()) s->clock.ticks = *host_virt_ptr();
    else dc_clock_capture(&s->clock);
    s->frame = g_gfx.frames;
    s->vbr = sh4_stc_vbr();
    s->seed = port_rand_state();
    s->depth = g_perf_depth;
    sh4_context_save(&s->cpu);
    session_cursor(&s->cursor);
    memcpy(s->sq, port_sq_hw, sizeof s->sq);
    gfx_lock();
    port_vram_sync();
    s->pvr = g_pvr;
    s->framed = g_pvr_framed;
    int ok = picture(s);
    gfx_unlock();
    if (ok) s->stacks = dc_coro_capture(&stack);
    if (s->stacks) s->memory = dc_memory_capture(latest ? latest->memory : NULL, &bytes);
    if (!s->memory) {
        release(s);
        return NULL;
    }
    /* Exclude the initial full image from the estimate. Keep this with
     * the snapshot so a branch also restores its history cost estimate. */
    if (latest) {
        u64 prior = latest->mean_delta;
        s->mean_delta = prior ? (prior * 7 + bytes) / 8 : bytes;
    }
    /* Count shared blocks and menu pins once. A pinned save can outlive
     * every automatic checkpoint, so skip the new one if it cannot fit. */
    s->bytes += sizeof *s + stack;
    retained += sizeof *s + stack;
    size_t limit = rewind_budget();
    while (!keep_history && retained + dc_memory_bytes() > limit) {
        if (!rewind_evict_oldest()) {
            release(s);
            return NULL;
        }
    }
    latest = s;
    QueryPerformanceCounter(&t1);
    QueryPerformanceFrequency(&hz);
    port_log("dc rewind: vb=%u frame=%u delta=%u stacks=%u capture_ms=%.3f prior_bytes=%u retained=%llu\n", vb, s->frame, bytes, stack,
             1000.0 * (double)(t1.QuadPart - t0.QuadPart) / (double)hz.QuadPart, held, retained + dc_memory_bytes());
    return s;
}

/* At high resolutions, one full pending image per second can consume
 * the ring before a minute passes. Space automatic checkpoints by the
 * observed cost, leaving room for the first full guest image. Keep the
 * original eviction guard for spikes and pinned slots. Manual saves are
 * never sampled, and the visual scrub ring has its own cadence. */
static void *capture(u32 vb)
{
    if (latest && latest->mean_delta) {
        u64 cost = latest->bytes + latest->mean_delta;
        u64 room = (u64)rewind_budget() * 9 / 10;
        u64 seconds = (cost * REWIND_SLOTS + room - 1) / room;
        if (seconds > 1 && (vb / PORT_VBLANK_HZ) % seconds) return NULL;
    }
    return capture_now(vb);
}

/* A request from presentation may be under a recursive gfx_lock. Let the
 * base finish the command and leave all presentation locks before pivoting. */
static int restore(void *token)
{
    Snapshot *s = token;
    if (pending || !s || !history_valid()) return 0;
    s->refs++;
    pending = s;
    return 1;
}

static const ConsoleRewindOps ops = {.safe = history_valid, .capture = capture, .restore = restore, .release = release,
                                     .discard = dc_clock_discard};

static void load(Snapshot *s)
{
    gfx_lock();
    port_vram_sync();
    dc_memory_restore(s->memory);
    g_pvr = s->pvr;
    g_pvr.fog_dirty = 1;
    g_pvr_framed = s->framed;
    g_gfx.frames = s->frame;
    pvr_tex_invalidate(0, PVRX_VRAM_SIZE);
    if (s->picture && g_gfx.frame && s->w == g_gfx.frame_w && s->h == g_gfx.frame_h)
        g_gfx.ctx->lpVtbl->CopyResource(g_gfx.ctx, (ID3D11Resource *)g_gfx.frame, (ID3D11Resource *)s->picture);
    gfx_unlock();
    sh4_context_load(&s->cpu);
    sh4_ldc_vbr(s->vbr);
    *port_rand_word() = s->seed;
    g_perf_depth = s->depth;
    memcpy(port_sq_hw, s->sq, sizeof s->sq);
    session_truncate(&s->cursor);
    if (!np_current()) dc_audio_restored();
    dc_coro_restore(s->stacks);
    if (np_current()) {
        /* A network tick begins exactly on a virtual blank. Reset both
         * the virtual time and the phase origin without sampling a timer. */
        *host_virt_ptr() = s->vb == 1 || !s->clock.ticks ? 0 : s->clock.ticks - 1;
        host_virt_to_tick();
    } else dc_clock_restore(&s->clock);
    dc_native_c_reset();
    latest = s;
    port_log("dc rewind: %s vb=%u frame=%u\n", g_scrub_replaying ? "preview from" : "resumed", port_vblank_count(), s->frame);
}

static void apply(void)
{
    Snapshot *s = pending;
    pending = NULL;
    for (int i = 0; i < SAVE_STATE_SLOTS; i++)
        if (slots[i] && slots[i]->vb > s->vb) release(slots[i]), slots[i] = NULL;
    load(s);
    release(s);
    if (second_test && !np_current()) {
        rewind_option("--rewind-test", second_test);
        second_test = NULL;
    }
}

#include "dc_rewind_keep.h"

/* Keep two client hash boundaries. A desync can invalidate the newest one,
 * so resume at the preceding boundary and validate against the host. */
static Snapshot *recent[2];

void dc_net_forget(void)
{
    for (int i = 0; i < 2; ++i) release(recent[i]), recent[i] = NULL;
}

void dc_net_remember(u32 tick)
{
    if (!parked || !safe() || port_vblank_count() != tick) return;
    Snapshot *s = capture_now(tick);
    if (!s) return;
    if (recent[0] && recent[0]->vb == tick) release(recent[0]);
    else {
        release(recent[1]);
        recent[1] = recent[0];
    }
    recent[0] = s;
}

u32 dc_net_recover_prefix(u32 prefix)
{
    Snapshot *s = recent[1];
    if (!s || s->vb <= 1 || s->vb - 1 > prefix || !dc_net_restore(NULL, s)) return 0;
    port_log("dc net: replaying confirmed inputs from tick %u\n", s->vb);
    return s->vb - 1;
}

void dc_rewind_barrier(void)
{
    if (console_rewind_ops != &ops) return;
    if (g_scrub_replaying) { /* the live run did not do this here, and the history is not the replay's to drop */
        rewind_preview_fail("the replay left the recorded run");
        return;
    }
    dc_net_forget();
    generation++;
    have_slot = 0;
    rewind_reset();
    release(pending);
    pending = NULL;
    for (int i = 0; i < SAVE_STATE_SLOTS; i++) release(slots[i]), slots[i] = NULL;
}

void dc_rewind_save(int slot, u64 key)
{
    if (!parked || !save_state_offered() || slot < 0 || slot >= SAVE_STATE_SLOTS || !safe()) return;
    Snapshot *s = capture_now(port_vblank_count());
    if (!s) return;
    s->key = key;
    release(slots[slot]);
    slots[slot] = s;
    have_slot = 1;
}

int dc_rewind_load(u64 key)
{
    if (!parked) return 0;
    for (int i = 0; i < SAVE_STATE_SLOTS; ++i)
        if (slots[i] && slots[i]->key == key && restore(slots[i])) {
            port_log("state: in-process load of slot %d at vblank %u\n", i + 1, slots[i]->vb);
            return 1;
        }
    return 0;
}

void dc_rewind_start(void)
{
    if ((host_fixed_clock() && !host_fast_until() && !dc_net_direct()) || !dc_coro_init()) return;
    console_rewind_ops = &ops;
    dc_rewind_preview_start();
    port_log("dc rewind: 64 KiB block history, parked game fibers\n");
}

void dc_rewind_boundary(void)
{
    if (g_scrub_replaying) {
        dc_coro_park();
        return;
    }
    /* Merge 32-bit VRAM stores at the same boundary on both peers. A
     * prediction can capture a partially uploaded movie texture between
     * renders. Capturing must not change the order of guest VRAM writes. */
    if (np_current()) {
        gfx_lock();
        port_vram_sync();
        gfx_unlock();
    }
    if (console_rewind_ops == &ops) {
        if (np_current() || dc_net_direct() || (rewind_available(1) && safe())) {
            dc_coro_park();
            return;
        }
        if (latest || pending || have_slot) dc_rewind_barrier();
    }
    if (rewind_preview_pending()) rewind_preview_work(); /* it cannot begin here: the Scrubber opens again and says so */
    dc_state_requests();
}

/* Runs on the manager's own stack. No provider callback replaces a stack
 * while the base still owns temporary file buffers or history references. */
void dc_rewind_poll(void)
{
    parked = 1;
    if (g_scrub_replaying) dc_rewind_preview_park();
    if (!pending && rewind_preview_work()) { parked = 0; return; }
    if (!pending && dc_host_poll(dc_net_poll)) { parked = 0; return; }
    if (!pending) dc_state_requests();
    if (!pending) rewind_tick(port_vblank_count());
    if (pending) apply();
    parked = 0;
}

/* Mode A owns these references independently of the scrub history. Only
 * the manager can synchronously pivot the suspended guest stacks. */
void *dc_net_capture(void *ctx, u32 tick, size_t *bytes)
{
    (void)ctx;
    /* Capture boot, but let the first controller enumeration finish on
     * confirmed inputs. Predicting which seats are present while clients
     * join can otherwise leave different devices at the first hash. */
    if (tick < 60 && (tick != 1 || np_current())) return NULL;
    if (!parked || !safe()) return NULL;
    u32 held = dc_memory_bytes();
    Snapshot *s = capture_now(port_vblank_count());
    if (s) *bytes = (size_t)s->bytes + dc_memory_bytes() - held;
    return s;
}

int dc_net_restore(void *ctx, void *token)
{
    Snapshot *s = token;
    (void)ctx;
    if (!parked || !s || (s->vb != 1 && s->generation != generation) || !restore(s)) return 0;
    apply();
    return 1;
}

void dc_net_release(void *ctx, void *token)
{
    (void)ctx;
    release(token);
}

int dc_rewind_test(const char *value)
{
    static int first;
    if (!first) {
        first = rewind_option("--rewind-test", value);
        return first;
    }
    second_test = value;
    return 2;
}
