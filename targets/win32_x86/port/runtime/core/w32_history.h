#ifndef W32_HISTORY_H
#define W32_HISTORY_H
#include "w32.h"
#include "session.h"
typedef struct Snapshot {
    u8 *bytes;
    size_t at,capacity;
    int load;
    struct WPages *pages;
    struct WGpu *gpu;
} Snapshot;
struct WPages *w_pages_new(struct WPages *previous);
void w_pages_drop(struct WPages *pages);
size_t w_pages_bytes(void);
size_t w_pages_base(void);
void w_pages_state(struct WPages *pages,int load,u32 *allocation);
void w_page_change(u32 first,u32 n,int discard);
void w_bytes(Snapshot *s,void *data,size_t size);
#define SAVE(v) w_bytes(s,&(v),sizeof(v))
void w_machine(Snapshot *s,int load);
int w_pack_checkpoint(void);
int w_gpu_save(Snapshot *s,size_t *size);
int w_gpu_compatible(Snapshot *s);
void w_gpu_drop(Snapshot *s);
void w_gpu_state(Snapshot *s);
/* Base session CLOCK streams. The in-process rewind also has a file tape. */
enum { W_SKIP,W_DELTA,W_EVENT_MS,W_EVENT_CODE,W_EVENT_VALUE,W_FRAME_AT,W_FRAME_MS,W_FRAME_HASH };
extern int w_playback;
void w_play_input(void);
void w_session_frame(void);
u32 w_session_picture(void);
u64 w_clock_position(void);
void w_clock_reset(int commit);
void w_clock_cursor(Snapshot *s);
void w_input_cursor(Snapshot *s);
u32 w_journal_count(void);
void w_io_cursor(Snapshot *s);
void w_jump_cursor(Snapshot *s);
void w_checkpoint_park(void *supervisor);
void w_checkpoint_record(u32 oldest,size_t budget);
void w_pages_ready(u32 left);
int w_pages_settled(void);
void w_audio_report(void);
void w_checkpoint_ready(u32 left);
int w_checkpoint_settled(void);
void w_pages_report(void);
void w_checkpoint_trim(u32 first,u32 last);
size_t w_checkpoint_bytes(void);
size_t w_checkpoint_base(void);
int w_checkpoint_seek(u32 target);
extern u64 w_fiber_epoch;
extern u32 w_worker_mask;
void w_worker_switch(void *next);
void w_checkpoint_barrier(void);
void w_clock_resume(void);
void w_clock_park(int restore);
u64 w_host_begin(void);
void w_host_end(u64 begin);
void w_frame_time(void);
void w_dispose_threads(void);
void w_jumps_park(int restore);
typedef struct Image Image;
typedef struct {
    u32 *pixels;
    u32 width,height,addr,site;
} Picture;
extern Picture w_display,w_cached;
extern u32 w_selected;
const u8 *w_indexed(u32 colors[256]);
Image *w_save_image(Image *previous);
void w_drop_image(Image *image);
size_t w_image_bytes(void);
void w_expand(const Image *image);
Image *w_lookup(u32 target);
void w_present_pick(void);
int w_gpu_pending(void);
void w_async_identity(void);
void w_resolve_display(void);
u32 w_picture(void);
u32 w_first_point(void);
void w_replay_reset(int commit);
void w_io_reset(int commit);
void w_io_barrier(void);
void w_files_resume(void);
void w_find_resume(WHandle *h);
void w_input_reset(void);
void w_start_date(void);
void w_clock_eager(void);
void w_clock_due(void);
extern u32 w_queued,w_script;
extern int w_preview,w_route_mark;
extern const ConsoleScrubOps w_scrub_ops;
void w_state_loader(Snapshot *s);
void w_state_heap(Snapshot *s);
void w_state_environment(Snapshot *s);
void w_state_user(Snapshot *s);
void w_state_console(Snapshot *s);
void w_state_process(Snapshot *s);
void w_state_clock(Snapshot *s);
void w_state_packs(Snapshot *s);
void w_state_timer(Snapshot *s);
void w_state_tls(Snapshot *s);
void w_state_messages(Snapshot *s);
void w_state_input(Snapshot *s);
void w_state_video(Snapshot *s);
void w_state_mem(Snapshot *s);
void w_shot(const char *path);
extern u32 w_stop; /* a script asked for the end of the run */
#endif
