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

/* The SDK's handle table rewinds with the guest. Keep its decoder addresses
 * stable, even across the first ADXT_Create or a return to the boot state. */
static MediaTalk *talks[8];
static u32 count, movie;

MediaTalk *dc_talk_new(void)
{
    if (count == sizeof talks / sizeof *talks) return NULL;
    if (!talks[count]) talks[count] = media_talk_new();
    if (!talks[count]) return NULL;
    return talks[count++];
}

int dc_talk_save(MediaTalkBank **bank)
{
    *bank = media_talk_save(talks, count);
    return !count || *bank != NULL;
}

void dc_talk_restore(const MediaTalkBank *bank)
{
    count = media_talk_restore(talks, count, bank);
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
