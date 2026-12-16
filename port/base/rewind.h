/* Game-thread history. Window/input code only posts commands. */
#ifndef PORT_REWIND_H
#define PORT_REWIND_H
#include "base.h"
#ifdef __cplusplus
extern "C" {
#endif
enum { REWIND_SLOT = 254 };
unsigned rewind_seconds(void);
void rewind_set_seconds(unsigned seconds);
typedef struct RewindUsage {
    u64 ram, gpu, estimated_ram, estimated_gpu;
    unsigned points;
} RewindUsage;
RewindUsage rewind_usage(void);
int rewind_enabled(void); /* gameplay preference, also for provider-owned rings */
void rewind_set_enabled(int on); /* player choice, saved for the next launch */
int rewind_supported(void); /* gameplay capability independent of preference */
const char *host_online_locked(void); /* online rooms allow only visual history */
int rewind_available(int gameplay);
void rewind_request(int scrub);
void rewind_key(void);
void rewind_pads(const HostPad *pad, u32 count);
void rewind_tick(u32 vb); /* save_state_tick, after file requests */
int rewind_safe_point(int load);
void rewind_reset(void);
void rewind_shutdown(void);
void rewind_scrub_on_window(void); /* separate window pump handles interactive history */
int rewind_scrub_paused(void); /* return true to resume at the selected checkpoint */
int rewind_evict_oldest(void); /* shared-block provider under budget pressure */
int rewind_option(const char *arg, const char *value);
void rewind_frame(void); /* after a non-interpolated frame, at scene_dump_poll */
u32 rewind_checkpoint(u32 vb); /* actual restart position, 0 if unavailable */
void rewind_ui(void *window, void (*event)(const void *), const char *shot);
void rewind_modal(const char *shot);
/* Live rooms keep polling and presenting while the player browses F6. */
void rewind_live_open(void);
int rewind_live_event(const void *event);
void rewind_live_update(void);
#if !__has_include(<SDL3/SDL.h>)
/* Standalone replays lack the SDL menu that draws the history overlay. */
static inline void rewind_live_present(void) {}
static inline void rewind_live_close(void) {}
#else
void rewind_live_present(void);
void rewind_live_paused(void); /* present.c, under the graphics lock */
void rewind_live_close(void);
#endif
void rewind_resume(u32 vb);
int scene_history_dump(int age);
#ifdef __cplusplus
}
#endif
#endif
