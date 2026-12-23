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
int rewind_online(void); /* a room is up: history is read only and play never pauses */
void rewind_online_room(int on); /* a title's own lobby (no Online screen) has a room up */
void host_notice(const char *utf8);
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
void rewind_live_present(void);
void rewind_live_paused(void); /* present.c, under the graphics lock */
void rewind_live_close(void);
void rewind_resume(u32 vb);
int rewind_resuming(void); /* a selected checkpoint waits for the next safe point */
void *rewind_token(u32 vb); /* rewind_history.h: the provider's own checkpoint at or before vb, for a read-only preview */
unsigned rewind_token_bounds(u32 *oldest, u32 *newest); /* how many there are, 0 if none */
int scene_history_dump(int age);
#ifdef __cplusplus
}
#endif
#endif
