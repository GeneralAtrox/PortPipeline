/* The live recording played back into the game from an earlier point, for the Scrubber's historical preview
 * (rewind_preview.c). The recording is only read: its own bytes are the replay's sections, from a checkpoint's cursor to
 * the live end, and nothing is recorded meanwhile (np_silent). A --replay in progress never gets here (rewind_available).
 * Nearest existing: session_load (session_file.c) - it reads a finished file from its start, before the game boots. */
#include <stdlib.h>
#include <string.h>
#include "base.h"
#include "session.h"
#include "session_priv.h"

/* A play option (Settings, a game's own) as the game reads it: kept as a note with the saves, so a replay gets it back. */
int port_play_option(const char *name, int live)
{
    char note[SAVE_NAME] = "*option-";
    s32 v = live;
    strncat_s(note, sizeof note, name, _TRUNCATE);
    if (session_note_replayed(note, &v, sizeof v) && v != live)
        port_log("session: %s is %d in the recording (%d in this run): the recording's is used\n", name, (int)v, live);
    session_save_read(note, &v, sizeof v, 1);
    return v;
}

static SessionCursor live;
static SessionPlayState outside;
static Buf play_was[ALL];
static u8 *saves; /* the replay moves entries about in this section (ahead_lift): it works on a copy */

int session_preview_begin(void)
{
    session_cursor(&live);
    if (live.full || g_scrub_replaying) return 0;
    saves = (u8 *)malloc(live.len[SAVES] + 1u);
    if (!saves) return 0;
    memcpy(play_was, session_play, sizeof play_was);
    outside = (SessionPlayState){.replay = 1, .reads = live.reads, .timer = live.timer, .pad = live.last};
    session_play_swap(&outside);
    session_events_preview(1);
    g_scrub_replaying = 1;
    session_preview_from(&live);
    return 1;
}

void session_preview_from(const SessionCursor *c)
{
    for (int i = 0; i < ALL; i++) session_play[i] = (Buf){.p = session_rec[i].p, .n = live.len[i], .at = c->len[i]};
    if (live.len[SAVES]) memcpy(saves, session_rec[SAVES].p, live.len[SAVES]);
    session_play[SAVES].p = saves;
    session_play_seek(c);
    session_other_play(NULL, c);
    session_events_play(NULL, c, &live);
}

/* Where the replay stands, as a cursor of the live recording. The saves copy's order must still be the recording's. */
void session_preview_cursor(SessionCursor *c, s32 timer, const HostPad *pad)
{
    for (int i = 0; i < ALL; i++) c->len[i] = session_play[i].at;
    c->reads = session_reads(), c->timer = timer, c->last = *pad;
    session_other_play(c, NULL);
    session_events_play(c, NULL, NULL);
}

int session_preview_clean(void)
{
    u32 at = session_play[SAVES].at, n = live.len[SAVES];
    return at >= n || !memcmp(saves + at, session_rec[SAVES].p + at, n - at);
}

void session_preview_end(void)
{
    if (!g_scrub_replaying) return;
    g_scrub_replaying = 0;
    memcpy(session_play, play_was, sizeof play_was);
    session_play_swap(&outside);
    session_events_preview(0);
    session_truncate(&live);
    free(saves);
    saves = NULL;
}
