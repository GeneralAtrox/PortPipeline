/* Same-process checkpoints. No stack bytes or host pointers go to disk. */
#ifndef DC_REWIND_H
#define DC_REWIND_H
#include "port.h"
#include "save_state.h"

typedef struct DcClock { u64 pos, ticks; } DcClock;
u32 dc_sound_phase(void);
void dc_clock_capture(DcClock *c);
void dc_clock_restore(const DcClock *c);
void dc_clock_discard(void);
typedef struct DcStacks DcStacks;
int dc_coro_init(void);
void dc_coro_park(void);
DcStacks *dc_coro_capture(u32 *bytes);
void dc_coro_release(DcStacks *s);
void dc_coro_restore(DcStacks *s);
void dc_rewind_start(void);
void dc_rewind_boundary(void);
void dc_rewind_poll(void);
void dc_state_requests(void);
int dc_rewind_test(const char *value);
void dc_rewind_barrier(void);
void dc_rewind_save(int slot, u64 key);
int dc_rewind_load(u64 key);
struct MediaTalkBank;
int dc_talk_save(struct MediaTalkBank **bank);
void dc_talk_restore(const struct MediaTalkBank *bank);
/* dc_rewind_preview.c, on the manager's stack: checkpoints apart from the history, which stays as it is */
void *dc_preview_capture(int anchor); /* anchor: only if it fits the budget */
void dc_preview_restore(void *state);
void dc_preview_release(void *state);
u32 dc_preview_vblank(const void *state);
void *dc_preview_tip(void *back); /* NULL: holds and returns the checkpoint the next one is compared with; else gives it back */
void dc_rewind_preview_park(void);
void dc_rewind_preview_start(void);
int dc_video_busy(void);
int dc_maple_writing(void);
void dc_audio_restored(void);
u8 *dc_vram_shadow(void);
void dc_vram_restore(void);
#endif
