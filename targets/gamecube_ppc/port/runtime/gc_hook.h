#ifndef GC_HOOK_H
#define GC_HOOK_H
#include "gc_port.h"

/* Registration and teardown run on the guest thread. One owner per function.
 * orig is the bare translated thunk, so nested guest calls still use their own hooks. */
typedef GcThunk GcOrigFn;
typedef void (*GcPreFn)(u32 addr, const TcArgs *a, void *ctx);
typedef void (*GcPostFn)(u32 addr, const TcArgs *a, GcRet *o, void *ctx);
typedef void (*GcAroundFn)(u32 addr, const TcArgs *a, GcRet *o, GcOrigFn orig, void *ctx);
extern u32 gc_hook_count;
extern u16 *gc_fn_hooked; /* a function's hook, one-based; 0: none */
u32 gc_caller(void);
int gc_hook_add(u32 owner, u32 addr, GcPreFn pre, GcPostFn post, GcAroundFn around, void *ctx);
void gc_hook_remove(u32 owner);
int gc_hook_enter(u32 index, u32 target, const TcArgs *a, GcRet *o);

/* One-shot input assist, sampled before the SI word is recorded. Return
 * nonzero to press A on this poll. Does not consume physical input. */
typedef int (*GcConfirmFn)(void);
extern GcConfirmFn gc_confirm_hook;
int gc_confirm_add(u32 owner, GcConfirmFn fn);

/* Called once per sample before SI encoding, on the guest thread. Host axes
 * are signed, positive right/down. A filter can change only the main stick. */
typedef void (*GcStickFn)(s8 *x, s8 *y);
extern GcStickFn gc_stick_hook;
int gc_stick_add(u32 owner, GcStickFn fn);

/* A modal overlay sees mapped player-one actions at a frame boundary.
 * Return nonzero to neutralise that sample (including both sticks and
 * triggers). Keep consuming through button release on dismissal. */
enum {
    GC_PAD_A = 1u, GC_PAD_B = 2u, GC_PAD_X = 4u, GC_PAD_Y = 8u, GC_PAD_START = 16u,
    GC_PAD_Z = 32u, GC_PAD_L = 64u, GC_PAD_R = 128u, GC_PAD_UP = 256u,
    GC_PAD_DOWN = 512u, GC_PAD_LEFT = 1024u, GC_PAD_RIGHT = 2048u
};
typedef int (*GcPanelFn)(u32 actions);
extern GcPanelFn gc_panel_hook;
int gc_panel_add(u32 owner, GcPanelFn fn);

/* The DSP addresses are nibble positions. base denotes the first ADPCM frame header. */
typedef struct GcPcmOverride {
    const s16 *pcm;
    u32 base, count;
} GcPcmOverride;
typedef int (*GcSampleFn)(u32 cur, u32 end, u32 loop, const u16 *coef, GcPcmOverride *out);
extern GcSampleFn gc_dsp_sample_hook;
int gc_dsp_sample_add(u32 owner, GcSampleFn fn);
#endif
