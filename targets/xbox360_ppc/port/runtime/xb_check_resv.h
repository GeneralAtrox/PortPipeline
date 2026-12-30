/* The check build's guest loads (XB_SERIAL=1 check runs only; xb_serial_spin.h).
 *
 * A guest thread can wait in a loop with no call in it: a spin lock's lwarx / stwcx. (Viva Pinata 821b3828 waits for -1 that way) or a plain
 * load (Viva Pinata 823ae490 waits for the message handler 823aef10 to clear 82715410). On a serial run such a loop never reaches a turn
 * point, so the thread it waits for never runs again. A build with XB_CHECK_UNITS=1 compiles each generated file that
 * tools/xb_check_units.py finds such a loop in with /FIxb_check_resv.h. This header routes the file's loads through xb_check_spin,
 * xb_check_load and xb_check_clock, which hand the turn on once the thread has read the same values SERIAL_SPIN times in a row with no guest
 * call between (and, for plain loads, no store), and then the load is made again.
 *
 * Play builds never include it: tc_rt.h and the generated code are unchanged, and so is every object a play build makes.
 * Not covered: a loop that stores on every pass, or waits on a vector load. xb_serial_watch.h stops the run and names it. */
#ifndef XB_CHECK_RESV_H
#define XB_CHECK_RESV_H
#include "tc_rt.h"
#include "xb_nativise.h"

int xb_check_spin(u32 a, u64 v);   /* each 1: another thread had a turn, load again */
int xb_check_load(u32 a, u64 v);
int xb_check_clock(u64 v);
void xb_check_store(void);

static __forceinline void xb_check_lwarx(u32 a, u32 z)
{
    tc_lwarx(a, z);
    if (xb_check_spin(a, (u32)tc_resv_v)) tc_lwarx(a, z);
}
static __forceinline void xb_check_ldarx(u32 a, u32 z)
{
    tc_ldarx(a, z);
    if (xb_check_spin(a, tc_resv_v)) tc_ldarx(a, z);
}
static __forceinline u64 xb_check_timebase(void)
{
    u64 v = tc_timebase();
    return xb_check_clock(v) ? tc_timebase() : v;
}

#define XB_CHECK_LOAD(name, type) \
    static __forceinline type xb_check_##name(u32 a) \
    { type v = name(a); return xb_check_load(a, v) ? name(a) : v; } \
    static __forceinline type xb_check_stack_##name(u8 *local, u32 sp, int offset) \
    { type v = xb_stack_##name(local, sp, offset); return xb_check_load(sp + (u32)offset, v) ? xb_stack_##name(local, sp, offset) : v; }
XB_CHECK_LOAD(rd8, u8)
XB_CHECK_LOAD(rd16, u16)
XB_CHECK_LOAD(rd32, u32)
XB_CHECK_LOAD(rd64, u64)
#undef XB_CHECK_LOAD
static __forceinline u16 xb_check_rd16r(u32 a) { return _byteswap_ushort(xb_check_rd16(a)); }
static __forceinline u32 xb_check_rd32r(u32 a) { return _byteswap_ulong(xb_check_rd32(a)); }
static __forceinline f32 xb_check_rdf32(u32 a) { union { u32 i; f32 f; } v; v.i = xb_check_rd32(a); return v.f; }
static __forceinline f64 xb_check_rdf64(u32 a) { union { u64 i; f64 f; } v; v.i = xb_check_rd64(a); return v.f; }

#define tc_lwarx(a, z) xb_check_lwarx(a, z)
#define tc_ldarx(a, z) xb_check_ldarx(a, z)
#define tc_timebase() xb_check_timebase()
#define rd8(a) xb_check_rd8(a)
#define rd16(a) xb_check_rd16(a)
#define rd32(a) xb_check_rd32(a)
#define rd64(a) xb_check_rd64(a)
#define rd16r(a) xb_check_rd16r(a)
#define rd32r(a) xb_check_rd32r(a)
#define rdf32(a) xb_check_rdf32(a)
#define rdf64(a) xb_check_rdf64(a)
#define xb_stack_rd8(l, s, o) xb_check_stack_rd8(l, s, o)
#define xb_stack_rd16(l, s, o) xb_check_stack_rd16(l, s, o)
#define xb_stack_rd32(l, s, o) xb_check_stack_rd32(l, s, o)
#define xb_stack_rd64(l, s, o) xb_check_stack_rd64(l, s, o)
/* A store is progress: the loop around it does more than wait. (name)(...) is the function itself. */
#define wr8(a, v) (xb_check_store(), (wr8)(a, v))
#define wr16(a, v) (xb_check_store(), (wr16)(a, v))
#define wr32(a, v) (xb_check_store(), (wr32)(a, v))
#define wr64(a, v) (xb_check_store(), (wr64)(a, v))
#define wrf32(a, v) (xb_check_store(), (wrf32)(a, v))
#define wrf32d(a, v) (xb_check_store(), (wrf32d)(a, v))
#define wrf64(a, v) (xb_check_store(), (wrf64)(a, v))
#define xb_stack_wr8(l, s, o, v) (xb_check_store(), (xb_stack_wr8)(l, s, o, v))
#define xb_stack_wr16(l, s, o, v) (xb_check_store(), (xb_stack_wr16)(l, s, o, v))
#define xb_stack_wr32(l, s, o, v) (xb_check_store(), (xb_stack_wr32)(l, s, o, v))
#define xb_stack_wr64(l, s, o, v) (xb_check_store(), (xb_stack_wr64)(l, s, o, v))
#endif
