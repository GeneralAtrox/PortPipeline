/* In-process machine state. The same field walk measures, saves and loads
 * each module. Never include files, audio devices or D3D handles here. */
#ifndef GC_REWIND_INTERNAL_H
#define GC_REWIND_INTERNAL_H
#include <string.h>
#include "gc.h"
#include "gc_rewind.h"

typedef struct GcState {
    u8 *data;
    size_t used;
    int load;
} GcState;

static inline void gc_state_bytes(GcState *s, void *field, size_t bytes)
{
    if (s->load) memcpy(field, s->data + s->used, bytes);
    else if (s->data) memcpy(s->data + s->used, field, bytes);
    s->used += bytes;
}
#define GC_FIELD(f) gc_state_bytes(s, (void *)&(f), sizeof(f))
#define GC_MODULES(X) X(main) X(mem) X(call) X(irq) X(hw) X(vi) X(si) X(exi) X(dvd) X(os) \
    X(dsp) X(dsp_zelda) X(dsp_zelda_mix) X(ai) X(musyx_dsp) X(snd) X(gx_state) X(gx_tex) X(gx_fifo) X(gx_efb) X(gx_texcache)
#define GC_DECLARE(name) void gc_state_##name(GcState *s);
GC_MODULES(GC_DECLARE)
#undef GC_DECLARE

typedef struct GcThreads GcThreads;
int gc_thread_manager(void (*work)(void));
void gc_thread_park(void);
GcThreads *gc_thread_capture(size_t *bytes);
void gc_thread_restore(GcThreads *saved);
void gc_thread_release(GcThreads *saved);
void gc_thread_finish(void);

typedef struct GcGpu GcGpu;
int gc_gpu_capture(GcGpu **out);
int gc_gpu_restore(GcGpu *gpu, int boot);
void gc_gpu_release(GcGpu *gpu);
/* Called each tick: keep surfaces for that many restart points, made one a call if ahead; 0 frees them */
void gc_gpu_reserve(u32 points, int ahead);
u64 gc_gpu_estimate(void);
u64 gc_gpu_bytes(const GcGpu *gpu);

void *gc_rel_capture(void);
void gc_rel_restore(void *saved);
void gc_rel_release(void *saved);
int gc_exi_writing(void);
void gc_rewind_barrier(void);
void gc_clock_reanchor(void);
void gc_clock_resume(u64 tb);
void gc_clock_exclude(s64 ticks);
extern int gc_state_test;
void gc_state_begin(void);
void gc_state_end(void);
int gc_state_busy(void);
int gc_state_work(void);
int gc_state_tick(void);
void gc_state_record(GcState *s);
void gc_devices(GcState *s);
u64 gc_state_time(u64 tb);
u64 gc_wall_time(void);
u64 gc_vi_deadline(void);
u64 gc_dvd_deadline(void);
int gc_state_poll_due(u64 deadline);
int gc_call_repeating(void);
u32 gc_status_period(u32 *key, u64 *limit, int *block);
int gc_clock_bucket(u64 *limit, u32 period);
u64 gc_fixed_now(void);
u32 gc_poll_phase(void);
void gc_poll_skip(u32 n);
int gc_state_pad(u32 *hi, u32 *lo);
void gc_card_replay(int begin);
void gc_ai_resync(void);
extern int gc_rewind_test_clock, gc_rewind_live_test;
extern u64 gc_ai_proof_hash;
int gx_rewind_image(char hex[65], const char *path);
int gc_rewind_option(const char *value);
void gc_rewind_proof(int restored);
#endif
