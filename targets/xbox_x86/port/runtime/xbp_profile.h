/* Forced only on the LLVM optimization partition. A polling back edge
 * must reload guest memory even if the slow scheduler call rarely fires.
 * Keep the actual tick logic in xb_rt.h. */
#ifndef XBP_PROFILE_H
#define XBP_PROFILE_H
#include <intrin.h>
#include "xb_rt.h"
#if defined(__FAST_MATH__) || defined(_M_FP_FAST) || __FINITE_MATH_ONLY__
#error Xbox guest arithmetic requires strict floating point
#endif
static __forceinline void xbp_profile_tick(XbCpu *c, u32 esp)
{
    _ReadWriteBarrier();
    XB_TICK();
}
#undef XB_TICK
#define XB_TICK() xbp_profile_tick(c, esp)
#endif
