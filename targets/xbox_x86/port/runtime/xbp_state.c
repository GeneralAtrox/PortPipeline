/* Base menu slots and F5/F8. Like GameCube, cache one exact in-process
 * checkpoint and rebuild process-local resources from boot on a cache miss.
 * All transfers run on the scheduler, while every guest fiber is parked. */
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "xbp_rewind_internal.h"
#include "xbp_d3d.h"
#include "xbp_display.h"
#include "xbp_net.h"
#include "save_state.h"
#include "port_addon.h"
#include "frame_diag.h"
#include "session.h"
#include "present.h"
void host_notice(const char *utf8);
const char *host_online_locked(void);
int xbp_rate_taped(void);
int xbp_state_sums_put(SaveStateOut *out, const u8 *memory, size_t bytes);
void xbp_state_sums_take(const SaveStateIn *in);
void xbp_state_explain(const u8 *memory, size_t bytes, u32 target, const char *file, char *why, size_t n);
typedef struct {
    RwState state;
    u8 *memory;
    void **pages;
    size_t written;
} Machine;
typedef struct {
    u64 ms, system;
    u32 frame, fixed, addons, rate;
    char memory[65], tape[65];
    u8 reserved[2];
} Mark;
static Machine boot, quick, rollback;
static XbpVsh *prior_programs[VSH_MAX];
static Mark cached, target;
/* A disk state replays guest observations from boot. Preserve the old
 * surface handles and query units only for a pre-upgrade tape prefix,
 * including when a player saves again after loading an older state. */
static u32 legacy_frames, loading_legacy;

int xbp_legacy_video(void)
{
    return xbp_state_loading && !g_scrub_replaying && xbp_frame_number() < loading_legacy;
}
static u64 generation;
static u32 width, height;
static char identity[96];
enum { BEGIN = 1, REQUEST, FINISH, NETWORK, RELAUNCH };
static int operation;
int xbp_relaunching;
static u32 launch_slot;
static u8 launch_page[4096];

static void release(Machine *m)
{
    if (!m->memory) return;
    unsigned slot = m->state.slot;
    rw_thread_drop(slot);
    rw_gpu_drop(slot);
    rw_query_drop(slot);
    rw_blocks_drop(slot);
    rw_hdd_drop(slot);
    free(m->pages);
    free(m->memory);
    free(m->state.data);
    *m = (Machine){0};
}

#define BYTES (2u * XBP_RAM_SIZE + RW_MMIO_SIZE)
static void copy_memory(u8 *p)
{
    memcpy(p, xbp_mem, XBP_RAM_SIZE);
    memcpy(p + XBP_RAM_SIZE, xbp_vm, XBP_RAM_SIZE);
    memcpy(p + 2u * XBP_RAM_SIZE, xbp_mmio, RW_MMIO_SIZE);
}

/* At entry only the image and kernel pages have ever been touched. Save
 * those without resetting the dirty bits needed by the first rewind. */
static int boot_pages(Machine *m)
{
    u8 *regions[] = {xbp_mem, xbp_vm, xbp_mmio};
    unsigned sizes[] = {XBP_RAM_SIZE, XBP_RAM_SIZE, RW_MMIO_SIZE};
    m->pages = malloc((BYTES / 4096) * sizeof *m->pages);
    if (!m->pages) return 0;
    for (unsigned i = 0; i < 3; ++i) {
#if XBP_TRACK_RAM
        if (i < 2) {
            for (u32 pg = 0; pg < XBP_RAM_SIZE / 4096u; pg++)
                if (xbp_page_gen(i * (XBP_RAM_SIZE / 4096u) + pg))
                    m->pages[m->written++] = regions[i] + pg * 4096u;
            continue;
        }
#endif
        ULONG page = 0;
        ULONG_PTR count = sizes[i] / 4096;
        if (GetWriteWatch(0, regions[i], sizes[i], m->pages + m->written, &count, &page) || page != 4096) {
            free(m->pages);
            m->pages = NULL;
            return 0;
        }
        m->written += count;
    }
    return 1;
}

static int capture(Machine *m, unsigned slot)
{
    m->state.slot = slot;
    if (slot == RW_BOOT && !boot_pages(m)) return 0;
    m->memory = malloc(m->pages ? m->written * 4096 : BYTES);
    if (!m->memory) { free(m->pages); *m = (Machine){0}; return 0; }
    if (!rw_transfer(&m->state, 0) || !rw_hdd_capture(slot)) {
        release(m);
        return 0;
    }
    if (m->pages) {
        for (size_t i = 0; i < m->written; ++i) memcpy(m->memory + i * 4096, m->pages[i], 4096);
    } else copy_memory(m->memory);
    return 1;
}

static void restore(Machine *m)
{
    rw_rebase();
    if (m->pages) {
        xbp_dirty(xbp_mem, 2u * XBP_RAM_SIZE);
        memset(xbp_mem, 0, XBP_RAM_SIZE);
        memset(xbp_vm, 0, XBP_RAM_SIZE);
        memset(xbp_mmio, 0, RW_MMIO_SIZE);
        for (size_t i = 0; i < m->written; ++i) memcpy(m->pages[i], m->memory + i * 4096, 4096);
        /* rw_shaders trims programs on rewind. Keep ownership of the old
         * branch until verification so even a failed load can resume it. */
        if (xbp_state_loading) {
            for (unsigned i = 0; i < VSH_MAX; ++i) free(g_xbp_vsh[i]);
        } else memcpy(prior_programs, g_xbp_vsh, sizeof prior_programs);
        memset(g_xbp_vsh, 0, sizeof prior_programs);
        g_xbp_nvsh = 0;
    } else {
        xbp_dirty(xbp_mem, 2u * XBP_RAM_SIZE);
        memcpy(xbp_mem, m->memory, XBP_RAM_SIZE);
        memcpy(xbp_vm, m->memory + XBP_RAM_SIZE, XBP_RAM_SIZE);
        memcpy(xbp_mmio, m->memory + 2u * XBP_RAM_SIZE, RW_MMIO_SIZE);
    }
    if (!rw_transfer(&m->state, 1) || !rw_hdd_restore(m->state.slot))
        xbp_stop("state", "cannot resume local checkpoint", m->state.slot);
}

static const char *id(void) { return identity; }

static void proof(const char *label)
{
    char hash[65];
    if (xbp_state_test && rw_shot(xbp_frame_number(), label, hash))
        port_log("xbox state: %s frame=%u sha256=%s pcm_frames=%llu\n",
                 label, xbp_frame_number(), hash, rw_pcm_frames());
}

static int save(SaveStateOut *out)
{
    u32 n;
    const u8 *data = xbp_tape_data(&n);
    Mark m = {rw_clock_ms(), rw_clock_system(), xbp_frame_number(),
              (u32)xbp_deterministic_clock, port_addons_active_mask(), (u32)xbp_rate_taped(), {0}, {0}, {0}};
    release(&quick);
    if (!data || !capture(&quick, RW_QUICK) || !xbp_sha256(quick.memory, BYTES, m.memory) ||
        !xbp_sha256(data, n, m.tape) || !save_state_block(out, "XB-MARK", 1, &m, sizeof m) ||
        !save_state_block(out, "XB-VIDEO", 1, &legacy_frames, sizeof legacy_frames) ||
        !save_state_block(out, "XB-INPUT", 1, data, n) || !xbp_state_sums_put(out, quick.memory, BYTES)) {
        release(&quick);
        return 0;
    }
    generation = rw_disk_generation;
    width = g_gfx.frame_w;
    height = g_gfx.frame_h;
    cached = m;
    port_log("xbox state: saved frame %u, %u input bytes, memory %s\n", m.frame, n, m.memory);
    proof("saved");
    return 1;
}

static int load(const SaveStateIn *in)
{
    Mark m;
    u32 n, length;
    char hash[65];
    const u8 *data = save_state_find(in, "XB-MARK", 1, &n);
    if (!data || n != sizeof m) return 0;
    memcpy(&m, data, n);
    data = save_state_find(in, "XB-VIDEO", 1, &n);
    loading_legacy = m.frame;
    if (data) {
        if (n != sizeof loading_legacy) return 0;
        memcpy(&loading_legacy, data, n);
        if (loading_legacy > m.frame) return 0;
    }
    data = save_state_find(in, "XB-INPUT", 1, &n);
    if (!data || !m.frame || m.frame > n / 8 || m.frame != save_state_vblank(in) ||
        m.fixed != (u32)xbp_deterministic_clock || m.addons != port_addons_active_mask() || m.rate != (u32)xbp_rate_taped() ||
        !xbp_sha256(data, n, hash) || memcmp(hash, m.tape, sizeof hash)) return 0;
    const u8 *live = xbp_tape_data(&length);
    proof("prior");
    if (quick.memory && generation == rw_disk_generation && width == g_gfx.frame_w &&
        height == g_gfx.frame_h && !memcmp(&m, &cached, sizeof m) &&
        live && length >= n && !memcmp(live, data, n)) {
        legacy_frames = loading_legacy;
        restore(&quick);
        port_log("xbox state: quick restore frame %u\n", m.frame);
        proof("quick");
        return 1;
    }
    xbp_state_sums_take(in);
    if (!xbp_tape_copy(data, n) || !capture(&rollback, RW_ROLLBACK)) {
        xbp_tape_end(0);
        return 0;
    }
    release(&quick);
    target = m;
    restore(&boot);
    rw_hdd_branch();
    xbp_state_loading = 1;
    port_log("xbox state: reconstructing frame %u from boot\n", m.frame);
    return 1;
}

static void resolve_video(int undo)
{
    rw_gpu_branch(undo);
    for (unsigned i = 0; i < VSH_MAX; ++i) {
        free(undo ? g_xbp_vsh[i] : prior_programs[i]);
        if (undo) g_xbp_vsh[i] = prior_programs[i];
        prior_programs[i] = NULL;
    }
    if (undo) g_xbp_nvsh = 0; /* restored by rw_shaders */
}

static void finish(void)
{
    char hash[65], why[400], text[512];
    u8 *p = malloc(BYTES);
    const char *file = rw_hdd_settle();
    int ok = 0, compared = 0;
    if (p && xbp_tape_done() == 1 && xbp_frame_number() == target.frame && !file) {
        copy_memory(p);
        compared = 1;
        ok = xbp_sha256(p, BYTES, hash) && !memcmp(hash, target.memory, sizeof hash);
    }
    if (!ok) xbp_state_explain(compared ? p : NULL, BYTES, target.frame, file, why, sizeof why);
    free(p);
    xbp_state_loading = 0;
    resolve_video(!ok);
    xbp_tape_end(ok);
    if (ok) {
        rw_hdd_rebuilt(1);
        legacy_frames = loading_legacy;
        SessionCursor empty = {0};
        session_truncate(&empty);
        frame_diag_truncate(0);
        xbp_state_resume(target.ms, target.system);
        port_log("xbox state: verified disk restore frame %u, memory %s\n", target.frame, hash);
        proof("disk");
    } else {
        port_log("xbox state: replay mismatch at frame %u, rolling back: %s\n", xbp_frame_number(), why);
        if (!rw_hdd_undo(RW_ROLLBACK)) xbp_stop("state", "cannot undo cache writes", target.frame);
        restore(&rollback);
        rw_hdd_rebuilt(0);
        snprintf(text, sizeof text, "Xbox state did not match: %s. Resumed the game where it was.", why);
        host_notice(text);
    }
    release(&rollback);
}

static const SaveStateProvider provider = {id, save, load};

/* Rooms start from a common deterministic reset. The boot token is local
 * to this process. Never serialize its stacks or hand it to netplay. */
void xbp_net_restart(int online)
{
    SessionCursor empty = {0};
    xbp_audio_pause();
    release(&quick);
    legacy_frames = 0;
    xbp_deterministic_clock = 0; /* boot was captured on the real clock */
    restore(&boot);
    resolve_video(0);
    session_truncate(&empty);
    frame_diag_truncate(0);
    host_set_fixed_clock(online);
    port_speed_allow(!online);
    xbp_deterministic_clock = online;
    if (online) *host_virt_ptr() = VIRT_HZ;
    xbp_net_clock();
    port_log("xbox online: reset for %s play\n", online ? "network" : "local");
}

void xbp_state_network(void)
{
    if ((!boot.memory && !xbp_net_active()) || xbp_state_loading) return;
    operation = NETWORK;
    rw_park();
}

/* Reuse the process-local entry checkpoint. Keep the HDD, input tape,
 * room, host clock and frame numbers continuous across XLaunchNewImage.
 * During disk replay, the rollback checkpoint still owns the old GPU. */
void xbp_relaunch(u32 page_slot)
{
    if (!boot.memory || !xbp_ram(page_slot, 4)) return;
    if (g_scrub_replaying) {
        rewind_preview_fail("the replay restarted the title");
        return;
    }
    const void *page = xbp_ram(rd32(page_slot), sizeof launch_page);
    if (!page) return;
    memcpy(launch_page, page, sizeof launch_page);
    launch_slot = page_slot;
    operation = RELAUNCH;
    rw_park();
}

static void relaunch(void)
{
    u32 frame = g_xd.frames;
    xbp_audio_pause();
    release(&quick);
    xbp_relaunching = 1;
    restore(&boot);
    xbp_relaunching = 0;
    if (!xbp_state_loading) resolve_video(0);
    g_xd.frames = frame;
    xbp_net_clock();
    u32 phys = xbp_alloc(sizeof launch_page, 4096, 0, XBP_KRES, 1);
    if (phys == ~0u) xbp_stop("relaunch", "cannot allocate launch page", frame);
    wr32(launch_slot, phys | XBP_KSEG);
    xbp_dirty(xbp_mem + phys, sizeof launch_page); memcpy(xbp_mem + phys, launch_page, sizeof launch_page);
    port_log("xbox: same-image relaunch at frame %u\n", frame);
}

int xbp_state_work(void)
{
    if (!operation) return 0;
    int op = operation;
    operation = 0;
    if (op == BEGIN) xbp_state_active = capture(&boot, RW_BOOT);
    else if (op == RELAUNCH) relaunch();
    else if (op == NETWORK) xbp_net_boundary();
    else if (op == FINISH) finish();
    else {
        u64 ms = rw_clock_ms(), system = rw_clock_system();
        xbp_audio_pause();
        if (!save_state_poll()) xbp_state_resume(ms, system);
    }
    return 1;
}

void xbp_state_begin(void)
{
    operation = BEGIN;
    rw_park();
    if (xbp_state_active && !xbp_state_loading) {
        sprintf_s(identity, sizeof identity, "Xbox-3-%.64s-%u", xbp_disc_digest, xbp_fn_count);
        save_state_provider(&provider);
    }
}

int xbp_state_tick(void)
{
    if (!xbp_state_active) return 0;
    u32 frame = xbp_frame_number(), marker = frame;
    xbp_state_event(&marker, sizeof marker);
    if (g_scrub_replaying) { /* xbp_rewind_tick parks next, for the Scrubber */
        if (marker != frame || xbp_tape_done() < 0) rewind_preview_fail("the replay fell out of step with the recording");
        return 0;
    }
    if (xbp_state_loading) {
        if (marker == frame && xbp_tape_done() >= 0 && frame < target.frame) return 1;
        operation = FINISH;
    } else {
        save_state_tick(frame);
        if (!save_state_pending) return 0;
        if (host_online_locked() || session_replaying() || rw_hdd_busy()) {
            save_state_drop("Xbox storage or session is busy");
            return 0;
        }
        operation = REQUEST;
    }
    rw_park();
    return 1;
}

void xbp_state_end(void)
{
    if (!xbp_state_active) return;
    save_state_provider(NULL);
    rw_hdd_rebuilt(0); /* closed while a state was loading */
    release(&quick);
    release(&rollback);
    release(&boot);
    xbp_state_active = 0;
}
