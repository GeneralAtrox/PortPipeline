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

/* adx_mw.c owns the handles. Keep the decoder objects stable on rewind. */
#if defined(GAME_H) && defined(MEDIA_H)
MediaTalk *dc_talk_new(void);
u32 dc_video_play(const char *file, float rate);
#define media_talk_new dc_talk_new
#define pg_video_play dc_video_play
#endif

#endif
