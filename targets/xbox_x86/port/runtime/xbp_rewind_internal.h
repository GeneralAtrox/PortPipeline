/* A checkpoint owns its own stack images, GPU copies and HDD journal.
 * Only the scheduler visits state. Never serialize pointers for disk use. */
#ifndef XBP_REWIND_INTERNAL_H
#define XBP_REWIND_INTERNAL_H
#include "xbp_rewind.h"
#include "xbp.h"

#include "rewind_limits.h"
#include "asan_enabled.h"
/* Keep a predecessor at 61 s when the 60 s link has been thinned. */
#define RW_SLOTS (REWIND_SLOTS + 1u)
enum { RW_BOOT = RW_SLOTS, RW_QUICK, RW_ROLLBACK, RW_PREVIEW, RW_TOTAL };
#if defined(_M_X64) && !PG_ASAN_ENABLED && !defined(XBP_GPU_REPLAY)
#define RW_FIBERS 1
#endif
typedef struct RwState {
    u8 *data;
    size_t pos, capacity;
    u64 extra; /* retained GPU and side allocations */
    unsigned slot;
    int load, failed;
} RwState;

void rw_bytes(RwState *s, void *address, size_t bytes);
#define RW(x) rw_bytes(s, &(x), sizeof(x))
void rw_main(RwState *s);
void rw_threads(RwState *s);
void rw_sync(RwState *s);
void rw_memory(RwState *s);
void rw_apc(RwState *s);
void rw_io(RwState *s);
void rw_disc(RwState *s);
void rw_kernel(RwState *s);
void rw_call(RwState *s);
void rw_cpu(RwState *s);
void rw_jumps(RwState *s);
void rw_hle(RwState *s);
void rw_audio(RwState *s);
void xbp_audio_pause(void);
void rw_device(RwState *s);
void rw_res(RwState *s);
void rw_state(RwState *s);
void rw_push(RwState *s);
void rw_vertices(RwState *s);
void rw_draw(RwState *s);
void rw_overlay(RwState *s);
void rw_shaders(RwState *s);
void rw_blocks(RwState *s);
void rw_query(RwState *s);
void rw_gpu(RwState *s);
void rw_texture_clear(void);
void rw_gpu_drop(unsigned slot);
void rw_thread_drop(unsigned slot);
void rw_hdd_drop(unsigned slot);
void rw_hdd_branch(void);
void rw_query_drop(unsigned slot);
void rw_blocks_drop(unsigned slot);
int rw_hdd_busy(void);
const char *rw_hdd_settle(void);
void rw_hdd_rebuilt(int keep);
int rw_hdd_capture(unsigned slot);
int rw_hdd_undo(unsigned slot);
int rw_hdd_restore(unsigned slot);
int rw_hdd_quiet(unsigned slot); /* no scratch write since that checkpoint and before the next */
/* xbp_rewind_walk.h, for xbp_rewind_preview.c: guest memory as one image, and the history read without changing it */
void rw_image_copy(u8 *image);
void rw_image_load(const u8 *image);
u32 rw_preview_points(u32 *oldest);
RwState *rw_preview_point(u32 before);
void xbp_tape_preview_end(void);
extern int g_scrub_replaying; /* base/rewind_preview.h: these two */
void rewind_preview_fail(const char *why);
extern int rw_enabled;
extern int xbp_relaunching;
void rw_barrier(void);
u32 rw_seek(u32 vb, int queue);
int rw_make_room(size_t bytes);
extern size_t rw_journal_bytes;
void rw_park(void);
void rw_scheduler(void);
int rw_transfer(RwState *s, int load);
void rw_rebase(void);
void rw_gpu_branch(int rollback);
int xbp_state_work(void);
extern int xbp_state_test, xbp_state_loading, xbp_state_active;
void xbp_state_begin(void);
int xbp_state_tick(void);
void xbp_state_end(void);
void xbp_state_cursor(RwState *s);
void xbp_state_event(void *data, u32 size);
int xbp_tape_copy(const u8 *data, u32 size);
int xbp_tape_done(void);
void xbp_tape_end(int commit);
const u8 *xbp_tape_data(u32 *size);
u64 xbp_state_ms(u64 value);
u64 rw_clock_ms(void);
u64 rw_clock_system(void);
void xbp_state_resume(u64 ms, u64 system);
extern u64 rw_disk_generation;
int rw_test_option(const char *arg);
int rw_shot(u32 frame, const char *label, char *digest);
u64 rw_pcm_frames(void);
extern u8 *xbp_vm, *xbp_mmio;
#define RW_MMIO_SIZE 0x02000000u
#define RW_IMAGE_BYTES (2u * XBP_RAM_SIZE + RW_MMIO_SIZE)
#endif
