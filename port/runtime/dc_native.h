/* What a game's compiled native C (native_c/, tools/dc_native_c.py) includes: the judged runtime tc_rt.h, so guest memory
 * (rd32, wr32), calls by guest address (tc_call), SR and the waits (tc_spin) are those of the translated C it replaces,
 * the tick rate (dc_rate.h), and a call that is safe from any caller. It needs a build with translator C.
 *
 * A native function keeps state of its own only if that state goes back with the guest: after its includes, a source with
 * writable statics includes dc_rewind_region.h, or sets them again in the manifest's on_reset. */
#ifndef DC_NATIVE_H
#define DC_NATIVE_H

#include "tc_rt.h"
#include "dc_rate.h"

int port_tx_fpu_whole(int whole);

/* tc_call with the float arguments from the TcArgs: a translated caller that keeps the whole FPU as state leaves the
 * runtime taking them from that state, and a native function in between does not write it. */
static __inline u32 dc_native_callv(u32 target, const TcArgs *args)
{
    int whole = port_tx_fpu_whole(0);
    u32 r0 = tc_call(target, args);
    port_tx_fpu_whole(whole);
    return r0;
}

static __inline u32 dc_native_call(u32 target, u32 r4, u32 r5, u32 r6, u32 r7)
{
    TcArgs args = {{0}, {0}, {0}, {0}};
    args.r[0] = r4, args.r[1] = r5, args.r[2] = r6, args.r[3] = r7;
    return dc_native_callv(target, &args);
}

#endif
