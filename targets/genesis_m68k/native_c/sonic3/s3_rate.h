/* A level that simulates faster than the console did: 120 or 144 passes a second of the main loop, where the cartridge
 * makes 60. The players, the camera and the backgrounds move by a share of their speeds in every pass. What counts
 * frames goes on in the passes that end a tick of the console. At the console's own rate each of these is the identity.
 *
 * A share needs no remainder of its own: the shares of a tick add up to the whole. The passes count themselves, so a
 * pass that takes two fields slows the game down for a moment, as it does on the console, and never splits a tick.
 *
 * Nearest existing: gen_rate.h - gen_sim_q16_step carries a remainder that the caller has to keep. */
#pragma once
#include "gen_native.h"
#include "gen_rate.h"

enum { S3_STILL, S3_BY_SPEED, S3_BY_PLAYER };
enum { S3_SLOTS = 110, S3_SLOT_SIZE = 0x4A, S3_PAST = 256 };
typedef struct { /* in gen_package, so it goes into the states */
    u32 looping;                          /* the main loop of a level is running at the higher rate */
    u32 phase;                            /* of the next pass in its tick, or of the one that runs: 0..gen_sim_hz()-1 */
    u32 primed;                           /* a tick has run since the loop began, so sprites[] is good */
    u32 at[S3_SLOTS][2];                  /* where the console's pass left an object that is ahead of it now */
    u32 shown[S3_SLOTS][2];               /* and where it stands for this pass */
    u8 ahead[S3_SLOTS], moves[S3_SLOTS];  /* it is; what moves it, S3_BY_SPEED or a player */
    u16 sprites[512];                     /* the sprite lists of the last tick, as the guest has them */
    u16 past_x[S3_PAST], past;            /* where the first player was in the last passes, and the next place */
    u16 player[2][2];                     /* the players at the tick */
    u8 pressed[2];                        /* buttons that went down in the passes since the last tick */
    u8 demo[2];                           /* the buttons a demo holds */
} S3Rate;
#define S3 ((S3Rate *)gen_package)

extern int s3_pass, s3_shares; /* a pass at the higher rate runs; and its code moves by shares now */

/* This pass brings the players to the end of a frame of the console, or just past it: what counts frames runs now. */
static inline int is_tick(void) { return !s3_shares || S3->phase + gen_native_hz() >= gen_sim_hz(); }

/* This pass's part of what the console does in one frame. The same to the left as to the right. */
static inline s32 share(s32 whole)
{
    if (!s3_shares) return whole;
    u64 size = (u64)(whole < 0 ? -(s64)whole : whole), phase = S3->phase, hz = gen_sim_hz();
    s32 part = (s32)(size*(phase + gen_native_hz())/hz - size*phase/hz);
    return whole < 0 ? -part : part;
}
static inline u32 share_word(u32 word) { return (u32)share((s16)word) & 0xFFFF; }

/* The speed that moves this far in one pass */
static inline s32 speed_for(s32 part) { return s3_shares ? part*(s32)gen_sim_hz()/(s32)gen_native_hz() : part; }

/* Smaller steps of a speed that grows fall ahead of the console's large ones, by this much in a pass (16.16 pixels). */
static inline s32 fall_ahead(s32 gravity)
{
    s32 hz = (s32)gen_sim_hz(), slower = (s32)gen_native_hz();
    return s3_shares ? share(gravity*128*(hz - slower)/hz) : 0;
}

/* Not the first pass of a frame of the console; outside the loop, a field that the console does not have */
static inline int s3_is_between(void)
{
    return S3->looping ? S3->phase >= gen_native_hz() : gen_sim_subtick() != 0;
}

/* A background that drifts by itself: how far it is `part` of the way from its last step to the next. In a pass that
 * does not end a tick the step is already in `drift`. */
static inline u32 s3_drift(u32 drift, u32 step)
{
    if (!s3_shares) return drift;
    u32 hz = gen_sim_hz(), gone = S3->phase + gen_native_hz();
    if (gone >= hz) return drift + (u32)((u64)step*(gone - hz)/hz);
    return drift - step + (u32)((u64)step*gone/hz);
}

void s3_run_objects(void);       /* one pass of all objects */
void s3_begin_pass(void);        /* of the level's main loop: up to the objects, */
void s3_end_pass(void);          /* from the camera to the sprites, */
void s3_stop_pass(void);         /* and the console's own time again */
