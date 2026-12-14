#ifndef DC_ADDONS_H
#define DC_ADDONS_H
#include "base.h"

int dc_addons_register(void);
int dc_display_option(const char *arg, const char *value);
int dc_addons_start(void);
extern const char dc_loose_owner[];
u32 dc_pads_read(HostPad pad[HOST_PADS]);
void dc_display_release(void);
s32 dc_stem_volume(s32 volume, int stem);

/* adx_mw.c owns the handles. Keep the host allocations alive and stable
 * through a rewind, and fence changes to the Core mixer registrations. */
#if defined(GAME_H) && defined(MEDIA_H)
MediaTalk *dc_talk_new(void);
u8 *dc_talk_load(MediaTalk *talk, u32 size);
void dc_talk_stop(MediaTalk *talk);
u32 dc_video_play(const char *file, float rate);
#define media_talk_new dc_talk_new
#define media_talk_load dc_talk_load
#define media_talk_stop dc_talk_stop
#define pg_video_play dc_video_play
#endif

#endif
