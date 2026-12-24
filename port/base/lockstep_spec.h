/* The lockstep check's watch list and emulator frames, for every console (lockstep_spec.c, lockstep_emu.c). A console's
 * half hands over how it reads guest memory first (lockstep_spec_mem): the Dreamcast's runtime/lockstep.c, and
 * base/lockstep_vb.c for a console whose game counts its own frames (the Saturn's console_sat.c). */
#ifndef LOCKSTEP_SPEC_H
#define LOCKSTEP_SPEC_H

#include <stdio.h>
#include "base.h"

#define MAX_KEY 16u

typedef struct EmuFrame {
    u32 label, on, rtc, jump, nkey;
    u8 r, l;
    s8 x, y;
    u32 key[MAX_KEY];
} EmuFrame;

#define LS_MAX_ITEMS 512u
#define LS_MAX_STEPS 8u

/* One watched item of the spec (lockstep_spec.c): its address steps and flags. */
typedef struct LsItem {
    u32 base, words, steps, key, rand, frames, paused, counter;
    s32 step[LS_MAX_STEPS];
    char name[32];
    const struct LsItem *gate; /* flag if=ITEM:VALUE: read only while that item's word equals gate_value */
    u32 gate_word, gate_value;
} LsItem;

typedef struct LsSpec {
    LsItem items[LS_MAX_ITEMS];
    u32 nitems, nkey;
    const LsItem *frames;  /* the game's frame counter (flag frames), if the spec names one */
    const LsItem *paused;  /* the game clock's pause count (flag paused) */
    const LsItem *counter; /* the label as a frame counter, not a timer copy (flag counter) */
} LsSpec;

/* Guest memory as the console's half reads it. */
typedef struct LsMem {
    int (*word)(u32 addr, u32 *w);   /* the aligned guest word at addr, as the guest reads it; 0 if it is not RAM */
    volatile u32 *(*host)(u32 addr); /* where a RAM word lives in host memory (the write watch); NULL if nowhere */
    u32 (*rand_state)(void);         /* @rand: the C library generator's state; NULL: the console has none */
    volatile u32 *(*rand_word)(void);
} LsMem;

/* lockstep_spec.c */
void lockstep_spec_mem(const LsMem *mem);                          /* before lockstep_spec_load */
int lockstep_spec_load(const char *path, LsSpec *spec);           /* appends the file's items; 0 on an error */
int lockstep_item_word(const LsItem *it, u32 j, u32 *w);          /* word j; 0 if it is not in guest RAM */
volatile u32 *lockstep_word_host(const LsSpec *spec, u32 n);      /* trace word n in host memory; NULL if none */
int lockstep_trace_word(const LsSpec *spec, u32 n, u32 *w);       /* trace word n now; 0 if it is not in guest RAM */

/* lockstep_emu.c */
u32 lockstep_load_emu(const char *path, EmuFrame **frames); /* the --lockstep file; the frame count, 0 if none */
void lockstep_rtc_date(u32 seconds, HostTime *t);            /* seconds from 1950-01-01 (the AICA's RTC) as a date */

#endif
