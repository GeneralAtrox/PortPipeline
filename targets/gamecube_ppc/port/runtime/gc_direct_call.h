/* Fixed main-DOL calls keep the dispatcher bookkeeping around a native call to their known thunk. */
#ifndef GC_DIRECT_CALL_H
#define GC_DIRECT_CALL_H

#include "gc_port.h"
#define GC_ENTER_HANDLED 2

int gc_direct_enter(u32 index, u32 target, const TcArgs *a, GcRet *o);
u32 gc_direct_return_r3(u32 target, const TcArgs *a, const GcRet *o, int watched_call);
f64 gc_direct_return_f1(u32 target, const TcArgs *a, const GcRet *o, int watched_call);

#define GC_DIRECT_CALL(name, type, result, index, thunk, target) \
void thunk(const TcArgs *a, GcRet *o); \
static __forceinline type name(const TcArgs *a) \
{ \
    GcRet o; \
    int watched_call = gc_direct_enter(index, target, a, &o); \
    if (!(watched_call & GC_ENTER_HANDLED)) thunk(a, &o); \
    return result(target, a, &o, watched_call); \
}
#endif
