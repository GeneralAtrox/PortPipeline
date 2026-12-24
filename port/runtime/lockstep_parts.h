/* The lockstep check's parts in their own files (lockstep.c is the rest). */
#ifndef LOCKSTEP_PARTS_H
#define LOCKSTEP_PARTS_H

#include <stdio.h>
#include "platform.h"

#include "lockstep_spec.h" /* the watch list and the emulator frames (base/lockstep_spec.c, lockstep_emu.c) */

/* lockstep_watch.c */
void lockstep_watch(volatile u32 *at, u32 frame); /* watches writes to at from here (on this thread); NULL stops */
void lockstep_watch_words(volatile u32 *const *at, u32 n, u32 frame); /* up to four words; n 0 stops */
/* logs each call of the host functions fn[0..count) (guest addresses guest[]) from here (on this thread; count 0
 * stops): words words at its first argument and n at the pointer at argument + off, with the frames word;
 * lockstep_entry_frame labels the calls that follow */
#define ENTRY_MAX 4u
void lockstep_entry(const u32 *fn, const u32 *guest, u32 count, u32 words, u32 off, u32 n, volatile u32 *frames);
void lockstep_entry_frame(u32 line, u32 label);

/* ta_digest.c: the display-list digest (hw_check.c's walk feeds it; tools/ta_digest.py compares) */
int ta_digest_option(const char *arg, const char *value);   /* --hw-dump F:FILE; 0 if not it */
void ta_digest_list(u32 list);                              /* a list's walk begins */
void ta_digest_header(const u32 *w, u32 words, int sprite); /* a polygon or sprite header */
void ta_digest_vertex(const u32 *w);                        /* a vertex parameter (a sprite's whole one) */
void ta_digest_strip(u32 frame);                            /* a strip ends */
void ta_digest_write(FILE *out, u32 list);                  /* the list's D line */
void ta_digest_scene_done(u32 frame);                       /* the scene's lists are walked */
int ta_digest_dumping(void);                                 /* --hw-dump is on and not done */

#endif
