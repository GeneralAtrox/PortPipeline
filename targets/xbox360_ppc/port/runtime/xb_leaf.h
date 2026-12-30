/* Direct translated leaf ABI. A leaf cannot throw, call out or see the frame walk. */
#ifndef XB_LEAF_H
#define XB_LEAF_H
#include "xb_nativise.h"
extern __declspec(thread) u32 tc_sp, tc_r12;
extern __declspec(thread) u64 xb_last_r;
extern __declspec(thread) f64 xb_last_f;
typedef void (*XbLeafThunk)(const u64 *, const f64 *, u64 *, f64 *);
int xb_leaf_ready(unsigned slot, XbLeafThunk expected);

static __forceinline f64 xb_leaf_float(f64 result, f64 input)
{
    union { f64 d; u64 bits; } v;
    v.d = result;
    return v.bits == 0x7ff8f1f1f1f1f1f1ull ? input : result;
}
#endif
