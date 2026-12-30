/* A call's 8 stack words left where they are. Translated C reads [r15 + 0..28] into TcArgs and the call writes them back
 * at the callee's entry sp, which is the same r15. sat_window counts the 8 reads and marks the window; the call
 * (sat_call_window.h) counts the 8 writes, or reads the words first when something it runs before the callee wants them.
 * Nearest existing: sat_inline_mem.h - the same counts for one access; a window is a whole call's. */
#ifndef SAT_WINDOW_H
#define SAT_WINDOW_H

#include "sat_wram.h"

extern u32 sat_window_sp; /* the window the next call takes; 0: its TcArgs holds the words */
void sat_window_read(TcArgs *a, u32 sp); /* the 8 counted bus reads */
void sat_window_copy(TcArgs *a, u32 sp); /* the 8 words without side effects */

/* plain work RAM, aligned and whole */
static __forceinline int sat_window_plain(u32 sp)
{
    return (SAT_PLAIN_H(sp, 4) || SAT_PLAIN_L(sp, 4)) && SAT_WRAM_AT(sp) <= SAT_WRAM_SIZE - 32u;
}

static __forceinline void sat_window(TcArgs *a, u32 sp)
{
    if (sat_window_plain(sp) && sat_read_counts(8)) sat_window_sp = sp;
    else sat_window_read(a, sp);
}

/* an overlay row's: its words are read without side effects, and sat_ovl_call counts them if it is a call out */
static __forceinline void sat_window_peek(TcArgs *a, u32 sp)
{
    if (sat_window_plain(sp)) sat_window_sp = sp;
    else sat_window_copy(a, sp);
}

#endif
