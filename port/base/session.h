/* session.c: the session recording, for replaying a play run exactly (its file comment has the details). The SDK's
 * timer goes through session_timer (platform.h). */
#ifndef SESSION_H
#define SESSION_H

#include "base.h"
#include "console.h"

int session_option(const char *arg, const char *value); /* --replay FILE, --record off; 0 if not ours */
void session_mark(const char *word);                    /* a word a recording keeps: what this play had on */
int session_marked(const char *word);                   /* the recording being replayed has that word */
int session_load(const char *path);                     /* a recording to replay; 0 if it cannot be read */
/* Opt in before the first local read. Translate each NpGame.confirmed
 * record to HostPads, then call session_confirmed_pads once with its original
 * guest VBlank. Disable on leave. No speculative reads enter the recording. */
void session_netplay_inputs(int enabled);
int session_inputs_deferred(void);
void session_confirmed_pads(u32 vb, u32 present, HostPad pads[HOST_PADS], s8 sticks[HOST_PADS][2]);
void session_pad(HostPad *pad);                         /* each pad read: recorded, or replaced by the replay's */
int session_pad_other(int player, HostPad *pad, s8 rs[2], int connected); /* after session_pad: player 0..7 (1..8)'s
                          * right stick rs, and player 1..7's pad (player 0's is session_pad's, pad unused): recorded,
                          * or the replay's; returns whether it is connected (player 0 always) */
void session_time(HostTime *t);                         /* each RTC read */
int session_save_replayed(const char *name, void *buf, u32 size); /* the replay's save read, -2 if none */
void session_save_read(const char *name, const void *buf, u32 size, int got); /* records a save read */
int session_note_replayed(const char *name, void *buf, u32 size); /* the replay's next save entry if it has this name: 1 and taken; else 0 and left */
void session_mix_ahead(u32 blanks);                     /* records the sound chip's blanks mixed ahead at this blank */
u32 session_mix_ahead_replayed(void);                   /* the replay's blanks mixed ahead at this blank, 0 if none */
#define SESSION_CLOCK_KINDS 8
u32 session_clock(int kind, u32 v, u32 nominal);        /* a value the machine took from the real clock, in stream kind
                          * (nominal: the same in a run and its replay): recorded; in a replay of a recording that has
                          * the stream, the recorded value instead (session_events.c, CLOCK) */
int session_clock_replay(int kind);                     /* a replay is giving the recording's values of that stream */
int session_clock_peek(int kind, u32 nth, u32 nominal, u32 *v); /* the stream's value nth after the next (0: the next), not
                          * taken: 1, or 0 if none */
/* A prefix of the recording. Includes the delta encoders' previous values. */
typedef struct SessionCursor {
    u32 len[5], bytes, reads, marks, events, clock[SESSION_CLOCK_KINDS];
    int full, marked, clive;
    s32 timer;
    HostPad last, other[8];
    u8 connected[8];
    s8 sticks[8][2];
    PgNativeMouse mouse;
} SessionCursor;
void session_cursor(SessionCursor *c);
void session_truncate(const SessionCursor *c);
/* The Scrubber's preview (session_preview.c): between begin and end the game is given the live recording again, and
 * session_cursor and session_truncate read and set the replay's position in it. */
int session_preview_begin(void); /* 0: the recording was off or cut short, so it cannot be replayed */
void session_preview_end(void);  /* the recording goes on where it was */
int session_preview_clean(void); /* a cursor taken now can be returned to */
int session_write_prefix(const char *path, const char *header, const SessionCursor *c, u32 vb);
u32 session_reads(void);                                /* pad reads so far */
int session_replaying(void);
int session_write(const char *path, const char *header); /* the recording so far; 0 on failure or if cut short */

/* The game's text, mouse and menu picks at this pad read (input.c, native_game.h): recorded in the EVENTS section, or in
 * a replay the recording's instead (session_events.c). */
#define SESSION_TEXT_MAX 256
#define SESSION_MENU_MAX 8
typedef struct SessionEvents {
    char text[SESSION_TEXT_MAX];
    int text_n, menu_n, mouse_on; /* mouse_on: the mouse is the game's (PG_MOUSE_POINTER or LOOK) */
    int menu[SESSION_MENU_MAX][2];
    PgNativeMouse mouse;
} SessionEvents;
void session_events_read(SessionEvents *live);
int session_events_replayed(void); /* the recording replayed has an EVENTS section */

#endif
