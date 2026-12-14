/* The Dreamcast kit's side of the Core media library (base/media/media.h PgMediaKit): its clock is the vertical blank
 * (a vertical-blank task, port_vblank_count), its sound output the AICA's vertical-blank mix (gfx/gfx_audio.c, started
 * by audio_start; media_mix is added after the AICA's voices), its picture gfx/gfx_movie.c's YCbCr layer over the frame,
 * and its log the game's. Files reach the player through the SDK module (sdk/adx_mw.c reads them with gdFs), so
 * read is left out. */
#include "platform.h" /* port_add_vblank_task, port_vblank_count, port_log, gfx_movie_show/hide */
#include "aica.h"     /* audio_start */
#include "media/media.h"
#include "media/video.h"
#include "dc_rewind.h"
#include <malloc.h>

/* ADXT keeps eight reusable decoder objects for the process lifetime.
 * During playback only the decoder changes. The encoded buffer is constant
 * until load, which may replace it. Stop removes the Core mix callback. */
static MediaTalk *talks[DC_TALKS];
static u32 count, movie;

MediaTalk *dc_talk_new(void)
{
    dc_rewind_barrier();
    if (count < DC_TALKS && talks[count]) return talks[count++];
    MediaTalk *t = media_talk_new();
    if (t && count < DC_TALKS) talks[count++] = t;
    return t;
}

/* A replay from the first blank reuses decoder allocations. Stop each
 * registered source before the SDK recreates its handles. */
void dc_net_reset_talks(void)
{
    while (count) media_talk_stop(talks[--count]);
}

u8 *dc_talk_region(u32 i, u32 *bytes)
{
    if (i >= count) return NULL;
    *bytes = _msize(talks[i]);
    return (u8 *)talks[i];
}

u8 *dc_talk_load(MediaTalk *t, u32 size)
{
    dc_rewind_barrier();
    return media_talk_load(t, size);
}

void dc_talk_stop(MediaTalk *t)
{
    if (t && media_talk_state(t) != MEDIA_TALK_STOP) dc_rewind_barrier();
    media_talk_stop(t);
}

u32 dc_video_play(const char *file, float rate)
{
    dc_rewind_barrier();
    movie = pg_video_play(file, rate);
    return movie;
}

int dc_video_busy(void)
{
    PgVideoStatus status;
    return movie && pg_video_query(movie, &status) &&
           (status.state == PG_VIDEO_PLAYING || status.state == PG_VIDEO_PAUSED);
}

static void dc_on_tick(PgMediaTickFn fn, void *arg) { port_add_vblank_task(fn, arg); }

const PgMediaKit pg_media_kit = {
    NULL, dc_on_tick, port_vblank_count, audio_start, gfx_movie_show, gfx_movie_hide, port_log,
};
