#ifndef XB_NATIVISE_H
#define XB_NATIVISE_H

#include "tc_rt.h"

u64 xb_tc_call_slot(unsigned slot, const TcArgs *args);
f64 xb_tc_callf_slot(unsigned slot, const TcArgs *args);
u64 xb_tc_call_slot_nv(unsigned slot, const TcArgs *args);   /* a callee that cannot reach a vector register (vector_carry) */
f64 xb_tc_callf_slot_nv(unsigned slot, const TcArgs *args);

/* The translated SP may contain any guest address. A host pointer is safe only
 * when every selected effective address shares its 512 MB mapping window.
 * The guest bytes and their access order are the same in both paths. */
static __forceinline u8 *xb_stack_local(u32 sp, int low, int high)
{
    const u32 window = 0xe0000000u;
    return (((sp ^ (sp + (u32)low)) | (sp ^ (sp + (u32)high))) & window)
        ? 0 : tc_base + tc_port_address(sp);
}

static __forceinline u8 *xb_stack_at(u8 *local, u32 sp, int offset)
{
    return local ? local + offset : tc_base + tc_port_address(sp + (u32)offset);
}

#define XB_STACK_ACCESS(bits, type, swap) \
    static __forceinline type xb_stack_rd##bits(u8 *local, u32 sp, int offset) \
    { return swap(*(const type *)xb_stack_at(local, sp, offset)); } \
    static __forceinline void xb_stack_wr##bits(u8 *local, u32 sp, int offset, type value) \
    { *(type *)xb_stack_at(local, sp, offset) = swap(value); }

/* Bytes stay observable, as tc_rt.h's rd8 and wr8 are: a thread can poll a byte of its own stack that another one sets */
static __forceinline u8 xb_stack_rd8(u8 *local, u32 sp, int offset) { return *(const volatile u8 *)xb_stack_at(local, sp, offset); }
static __forceinline void xb_stack_wr8(u8 *local, u32 sp, int offset, u8 value) { *(volatile u8 *)xb_stack_at(local, sp, offset) = value; }
XB_STACK_ACCESS(16, u16, _byteswap_ushort)
XB_STACK_ACCESS(32, u32, _byteswap_ulong)
XB_STACK_ACCESS(64, u64, _byteswap_uint64)
#undef XB_STACK_ACCESS

static __forceinline f32 xb_stack_rdf32(u8 *local, u32 sp, int offset)
{
    union { u32 i; f32 f; } value;
    value.i = xb_stack_rd32(local, sp, offset);
    return value.f;
}

static __forceinline f64 xb_stack_rdf64(u8 *local, u32 sp, int offset)
{
    union { u64 i; f64 f; } value;
    value.i = xb_stack_rd64(local, sp, offset);
    return value.f;
}

static __forceinline void xb_stack_wrf32d(u8 *local, u32 sp, int offset, f64 value)
{
    xb_stack_wr32(local, sp, offset, ppc_single_bits(value));
}

static __forceinline void xb_stack_wrf64(u8 *local, u32 sp, int offset, f64 value)
{
    union { u64 i; f64 f; } bits;
    bits.f = value;
    xb_stack_wr64(local, sp, offset, bits.i);
}

#endif
