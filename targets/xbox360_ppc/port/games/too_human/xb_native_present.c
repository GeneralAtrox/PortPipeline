/* Too Human: a finished frame seen by the frame limiter in the step it finishes in (gen_xbox.py compiles gen/fn_82a6ee60.c as fn_82a6ee60_tx, native.json).
 *
 * The limiter 8296b5e0 runs once a game step, 60 times a second. It reads the render thread's "frame finished" messages (8296b4e0, which lowers the
 * count of frames in flight at +0x598), waits for the vertical blank when the step took less than a 60th of a second, resets the blank's event
 * (82a6ee60, called from nowhere else) and queues the next frame only when none is in flight. A frame that finished during that wait is still counted,
 * its message unread, so the step queued nothing: with the processor and the graphics idle the game drew every second step, 30 frames a second.
 *
 * Here the messages are read again right after the event is reset, with the same function and without waiting, so the limiter's own test sees the
 * frame that has finished. One still being drawn has sent no message and is in flight as before. The step, the clock and the game's results are the
 * same: the step is made 60 times a second either way, and takes its time from the clock.
 * XB_TH_PRESENT=0: the original order.
 * Nearest existing: xb_native_th.c, the other native function; that one replaces a loop's arithmetic, this one adds a read. */
#include <stdlib.h>
#include "tc_rt.h"
#include "base.h"   /* port_log */

extern __declspec(thread) u32 tc_sp;
#define ARGS u64 r3, u64 r4, u64 r5, u64 r6, u64 r7, u64 r8, u64 r9, u64 r10, \
             f64 f1, f64 f2, f64 f3, f64 f4, f64 f5, f64 f6, f64 f7, f64 f8, f64 f9, f64 f10, f64 f11, f64 f12, f64 f13
#define PASS r3, r4, r5, r6, r7, r8, r9, r10, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13
u64 fn_82a6ee60(ARGS);
u64 fn_82a6ee60_tx(ARGS);
u64 fn_8296b4e0(u64 r3, u64 r4, u64 r6, u64 r7, u64 r8, u64 r9, u64 r10, f64 f1, f64 f2, f64 f3, f64 f4, f64 f5, f64 f6, f64 f7, f64 f8, f64 f9,
                f64 f10, f64 f11, f64 f12, f64 f13);

u64 fn_82a6ee60(ARGS)
{
    static int on = -1;
    u32 sp = tc_sp, game, render;
    u64 r = fn_82a6ee60_tx(PASS);
    if (on < 0) {
        const char *e = getenv("XB_TH_PRESENT");
        on = !(e && e[0] == '0');
        port_log("native 82a6ee60 (XB_TH_PRESENT): finished frames read again after the blank %s\n", on ? "on" : "off");
    }
    if (!on || (game = rd32(0x833332e0u)) == 0 || (render = rd32(game + 0x4cu)) == 0) return r;
    if ((u32)r3 != rd32(render + 0x954u) || (s32)rd32(render + 0x598u) < 1) return r;   /* not the blank's event, or nothing in flight */
    tc_sp = sp;   /* the limiter's frame: the read runs below it, as its own call does */
    (void)fn_8296b4e0(render, 0, 0, 0, 0, 0, 0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0);
    tc_sp = sp;
    return r;
}
