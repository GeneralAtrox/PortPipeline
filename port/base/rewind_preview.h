/* The Scrubber's historical preview: any vertical blank the gameplay history covers is rebuilt at native resolution with
 * its draw ids, then the game goes back to exactly where it was. The console supplies ConsoleScrubOps (console.h) and
 * calls rewind_preview_work each time its game is parked at a safe place. Everything here is the game's thread.
 *   1. begin   the console saves the live machine: the Resume Anchor L
 *   2. seek    it restores the nearest checkpoint K, reading the history without changing it
 *   3. replay  the game runs from K on the inputs and clocks it was recorded with: silent, unpaced, nothing shown
 *   4. land    the first frame presented at or after the wanted blank N is recorded with its draw ids
 *   5. show    the Scrubber opens on it. The game stays parked just after N (the state M), so +1f runs one frame
 *   6. end     L is restored. "Resume here" is the ordinary rewind, made from there */
#ifndef PORT_REWIND_PREVIEW_H
#define PORT_REWIND_PREVIEW_H
#include "console.h"
#ifdef __cplusplus
extern "C" {
#endif
/* A frame can be drawn a few blanks before the blank it is shown at, so a seek starts at least this far before N. */
enum { REWIND_PREVIEW_LEAD = 4 };
extern int g_scrub_replaying;     /* scrub_pick.c: from the first seek until L is back */
extern int g_audio_preview_mute;  /* audio_out.c: nothing the replayed game mixes is heard */

/* --- the Scrubber --- */
int rewind_preview_supported(void);
int rewind_preview_reaches(u32 vb);       /* the history can rebuild this blank */
void rewind_preview_request(u32 vb);      /* rebuild the frame shown at vb: the Scrubber closes and opens again on it */
void rewind_preview_pick(u32 vb, f32 x, f32 y); /* click before the rebuild, in fractions of the thumbnail */
void rewind_preview_step(u32 vb, int dir);  /* the frame shown just before (-1) or after (1) the one at vb */
void rewind_preview_settle(u32 vb);       /* each frame the Scrubber draws: asks once the choice has rested for 150 ms */
int rewind_preview_pending(void);         /* a request waits for the console */
u32 rewind_preview_opens_at(void);        /* the blank the Scrubber opens on: the rebuilt one, or the one that failed; 0: the newest */
const char *rewind_preview_note(void);    /* why the last request failed, or "" */
void rewind_preview_select(int age, u32 vb); /* the exact blank chosen beside history sample age; vb 0: the sample's own */
u32 rewind_preview_vblank(int age);       /* the blank chosen for that sample */
int rewind_preview_native(int age);       /* the picked frame is the one chosen */
int rewind_preview_shot(const char *path); /* headless --scrub-at V:AGE with AGE above 0; 0: not a preview */
void rewind_preview_from_pause(void);     /* asked for while paused: pause again afterwards */
void rewind_repause(void);                /* rewind_ui.cpp */

/* --- the console --- */
int rewind_preview_work(void);            /* parked: 1 if the preview did something (let the game go on), 0 if there is none */
u32 rewind_preview_target(void);          /* the blank being sought, 0 if none */
void rewind_preview_frame(u32 vb);        /* a replayed frame was presented at vb */
int rewind_preview_skip_draw(void);       /* this replayed frame is too early to be the one: it need not be drawn */
void rewind_preview_unarmed(void);        /* a frame's drawing began without draw ids */
void rewind_preview_fail(const char *why); /* the replay left its recording: give up and restore L */
#ifdef __cplusplus
}
#endif
#endif
