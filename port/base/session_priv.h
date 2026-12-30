/* session.c's recording buffers, shared with session_other.c (players 2..8 and the right sticks): split from session.c
 * at its 400-line cap; also session_events.c (the sixth and seventh sections). session_file.c reads and writes the recording. */
#ifndef SESSION_PRIV_H
#define SESSION_PRIV_H

#include <stdio.h>
#include "session.h"
#include "rewind.h"
enum { MARKS = 1024, SESSION_HEADER = 4096 };
extern char session_marks[MARKS];
extern char session_header[SESSION_HEADER];
void session_other_cursor(SessionCursor *out, const SessionCursor *in);
void session_events_cursor(SessionCursor *out, const SessionCursor *in);

typedef struct Buf {
    u8 *p;
    u32 n, cap, at; /* at: the replay's read position */
} Buf;

#define SAVE_NAME 32u /* the name before each entry of the saves section */
enum { PAD, TIMER, RTC, SAVES, SECTIONS, OTHERS = SECTIONS, ALL };

/* Player 0..7 (1..8): the host's pads A..D, and a game's own players beyond them. Player 0's entry holds only its
 * right stick (its pad is PadEntry's); the others' hold the pad and the right stick. flags bit 0: connected.
 * Nothing is sized at 4 players. */
#define OTHERS_MAX 8
typedef struct OtherEntry {
    u32 read, vblank, buttons;
    u8 l, r;
    s8 x, y;
    u8 player, flags;
    s8 rx, ry;
} OtherEntry;

extern Buf session_rec[ALL], session_play[ALL]; /* the recording made, and the one replayed (session_load) */
extern u32 session_play_reads;                   /* the replayed recording's pad reads */
extern int session_disk;                         /* --record off forbids even historical prefix exports */
static inline int session_recording(void) { return session_disk || rewind_enabled(); }
extern int g_session_replay;                     /* --replay given */
void session_put(Buf *b, const void *p, u32 n);  /* appends to a section being recorded */
const u8 *session_take(int s, u32 n);            /* the replay's next n bytes of a section, or NULL at its end */
/* session_preview.c: the replay's own state, apart from the sections */
typedef struct SessionPlayState {
    int replay, ended, out_of_step;
    u32 until, reads;
    s32 timer, timer_live;
    HostPad pad;
} SessionPlayState;
extern int g_scrub_replaying; /* scrub_pick.c: the Scrubber's preview is replaying the live recording */
void session_play_swap(SessionPlayState *s);
void session_play_seek(const SessionCursor *c);
void session_preview_from(const SessionCursor *c); /* the replay goes on from c, a cursor of the live recording */
void session_preview_cursor(SessionCursor *c, s32 timer, const HostPad *pad);
void session_other_play(SessionCursor *out, const SessionCursor *in);
void session_events_play(SessionCursor *out, const SessionCursor *in, const SessionCursor *end);
void session_events_preview(int on); /* sets aside the file replay's state and the tick the game has, or gives them back */
int session_events_write(FILE *f, const SessionCursor *c);
int session_events_load(FILE *f);                /* 1: read, or the file has none; 0: cut short */
int session_clock_write(FILE *f, const SessionCursor *c);
int session_clock_load(FILE *f);                 /* as session_events_load */

#endif
