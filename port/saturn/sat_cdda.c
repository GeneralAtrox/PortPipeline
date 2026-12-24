/* CD-DA: the audio tracks of the game disc, played as the drive plays them. The CD block (sat_cd.c) reads each audio
 * sector (2352 bytes: 588 stereo 16-bit samples at 44100 Hz, little-endian) at the 75 a second the drive turns, and
 * hands it to the base's output (base/audio_out.c). A run without a window or on the fast clock (`--headless`, `--fast`)
 * plays nothing. The SCSP's mixing of the disc input (volume, pan) is not modelled: the player gains apply to the decoded sectors.
 *
 * Nearest existing: runtime/ (the Dreamcast kit's ADX music path) - that decodes the game's own streamed files; here
 * the disc holds plain PCM, so this is only the queue. */
#include <windows.h>
#include <string.h>
#include "sat.h"
#include "sat_cd.h"
#include "audio_out.h"
#include "netplay.h"
#include "sat_sys.h"
#include "sat_scsp.h"
#include "sat_stems.h"

enum { QUEUE_SECTORS = 48 }; /* the most held: a sector past that is lost, as a late one is on a real drive */
enum { LEAD_SECTORS = 6 };   /* silence before a sector that finds the output empty: 80 ms for a late frame to use up */

/* Keep the lead on our side of SDL, handing over only the bytes requested.
 * One producer publishes whole sectors. A track change publishes a cut at
 * the current tail, so even sectors posted before the next callback survive
 * if they belong to the new track. Never reuse storage still being read.
 * Spare slots let a full queue and a new lead coexist until that callback. */
enum { RING = 128 };
static u8 g_pcm[RING][SAT_SECTOR];
static volatile LONG g_head, g_tail, g_cut;
static u32 g_start; /* producer's last cut */

static void pull(void *user, AudioOut *out, u32 bytes)
{
    static u32 offset, last_cut;
    u32 head = (u32)g_head, tail = (u32)InterlockedCompareExchange(&g_tail, 0, 0);
    u32 cut = (u32)InterlockedCompareExchange(&g_cut, 0, 0);
    (void)user;
    if (cut != last_cut) {
        last_cut = head = cut, offset = 0;
        InterlockedExchange(&g_head, (LONG)head);
        audio_out_rest(out);
        tail = (u32)InterlockedCompareExchange(&g_tail, 0, 0);
    }
    while (bytes && head != tail) {
        u32 n = SAT_SECTOR - offset;
        if (n > bytes) n = bytes;
        audio_out_put(out, g_pcm[head % RING] + offset, n);
        bytes -= n;
        offset += n;
        if (offset == SAT_SECTOR) {
            offset = 0;
            InterlockedExchange(&g_head, (LONG)++head);
        }
    }
}

static void enqueue(const u8 *sector, u32 count)
{
    u32 tail = (u32)g_tail;
    for (u32 i = 0; i < count; ++i)
        memcpy(g_pcm[(tail + i) % RING], sector + i * SAT_SECTOR, SAT_SECTOR);
    InterlockedExchange(&g_tail, (LONG)(tail + count));
}

static AudioOut *g_out;
static u32 g_sectors, g_last_vb;
static int g_ff; /* fast forward is on: sectors are dropped (sat_audio.c says why), its first fades out, the next one in */

/* a disc track is playing: a sector came in the last few blanks (a black screen with music does not run fast) */
int sat_cdda_playing(void) { return g_sectors && sat_vblank_count() - g_last_vb < 8u; }

void sat_cdda_enable(int on)
{
    if (!on || g_out) return;
    g_out = audio_out_open(44100u);
    if (!g_out) {
        port_log("cdda: no output, music stays silent\n");
        return;
    }
    audio_out_pull(g_out, pull, NULL);
    audio_out_start(g_out);
}

/* what the device holds stops */
void sat_cdda_flush(void)
{
    sat_stems_flush();
    g_start = (u32)g_tail;
    InterlockedExchange(&g_cut, (LONG)g_start);
}

static u32 lost, dry; /* the output full, or empty when the next sector came: a gap in the music (the first of a track counts too) */
void sat_cdda_stats(u32 *gaps, u32 *lost_sectors, u32 *ran_dry)
{
    *gaps = g_out ? audio_out_gaps(g_out, NULL) : 0u, *lost_sectors = lost, *ran_dry = dry;
}

void sat_cdda_push(const u8 *raw)
{
    static s16 fade[SAT_SECTOR / 2];
    u32 tail = (u32)g_tail, used = tail - (u32)InterlockedCompareExchange(&g_head, 0, 0);
    u32 queued = used < tail - g_start ? used : tail - g_start;
    g_last_vb = sat_vblank_count();
    if (g_sectors++ % 750u == 0)
        port_log("cdda: audio sector %u played so far (a window run plays it), %u sectors lost, ran dry %u times, the device played silence mid-music %u times\n",
                 g_sectors, lost, dry, g_out ? audio_out_gaps(g_out, NULL) : 0u);
    raw = sat_stems_cd(raw);
    if (!g_out || np_silent() || port_game_speed() != 100u) return;
    if (used + (queued ? 1u : LEAD_SECTORS + 1u) > RING) {
        lost++;
        return;
    }
    if (sat_sys_speed() != 1u) {
        if (!g_ff && queued && queued < QUEUE_SECTORS) {
            sat_audio_fade(fade, (const s16 *)raw, SAT_SECTOR / 4u, 0);
            enqueue((const u8 *)fade, 1);
        }
        g_ff = 1;
        return;
    }
    if (g_ff) { /* the drive's place now, in from silence: the queue is empty, so the lead below comes first */
        g_ff = 0;
        sat_audio_fade(fade, (const s16 *)raw, SAT_SECTOR / 4u, 1);
        raw = (const u8 *)fade;
    }
    if (queued >= QUEUE_SECTORS) {
        lost++;
        return;
    }
    if (!queued) {
        static const u8 silence[LEAD_SECTORS * SAT_SECTOR] = {0};
        dry++;
        enqueue(silence, LEAD_SECTORS);
    }
    enqueue(raw, 1);
}
