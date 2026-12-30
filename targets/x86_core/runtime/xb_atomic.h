/* Win32 ports have shared, contiguous guest RAM. Validate the entire operand
   before issuing a single x86 locked instruction, even for a failed compare.
   Alignment of the guest address is never rounded up or down. */
#ifndef XB_ATOMIC_H
#define XB_ATOMIC_H
#ifdef W32_PORT
#if !defined(_M_X64) && !defined(_M_IX86)
#error Win32 guest unaligned interlocked operations require an x86 host
#endif
#include <intrin.h>
#include <string.h>
u8 *w_ptr(u32 va, u32 size, int write);

#define XB_RMW(W, T, S) \
static inline u32 xb_rmw##W(u32 addr, u32 op, u32 value, u32 compare) \
{ \
    volatile T *p = (volatile T *)w_ptr(addr, W/8, 1); \
    switch (op) { \
    case XB_SWAP: return (u##W)_InterlockedExchange##S(p, (T)value); \
    case XB_CAS: return (u##W)_InterlockedCompareExchange##S(p, (T)value, (T)compare); \
    case XB_AND: return (u##W)_InterlockedAnd##S(p, (T)value); \
    case XB_OR: return (u##W)_InterlockedOr##S(p, (T)value); \
    default: return (u##W)_InterlockedExchangeAdd##S(p, (T)value); \
    } \
}
#else
/* The single-vector judge and cooperative Xbox fibers have no concurrent
   guest instruction between rd and wr. Include the write on a failed CAS. */
#define XB_RMW(W, T, S) \
static inline u32 xb_rmw##W(u32 addr, u32 op, u32 value, u32 compare) \
{ \
    u32 old = rd##W(addr); \
    switch (op) { \
    case XB_SWAP: break; \
    case XB_CAS: if (old != compare) value = old; break; \
    case XB_AND: value &= old; break; \
    case XB_OR: value |= old; break; \
    default: value += old; break; \
    } \
    wr##W(addr, (u##W)value); \
    return old; \
}
#endif
enum { XB_SWAP, XB_CAS, XB_AND, XB_OR, XB_ADD };
XB_RMW(8, char, 8)
XB_RMW(16, short, 16)
XB_RMW(32, long, )
#undef XB_RMW

static inline u64 xb_rmw64(u32 addr, u64 value, u64 compare, u32 locked)
{
#ifdef W32_PORT
    u8 *p = w_ptr(addr, 8, 1);
    u64 old;
    if (locked)
        return (u64)_InterlockedCompareExchange64((volatile __int64 *)p, (__int64)value, (__int64)compare);
    memcpy(&old, p, sizeof(old));
    if (old != compare) value = old;
    memcpy(p, &value, sizeof(value));
#else
    u64 old = rd32(addr);
    (void)locked;
    old |= (u64)rd32(addr + 4u) << 32;
    if (old != compare) value = old;
    wr32(addr, (u32)value);
    wr32(addr + 4u, (u32)(value >> 32));
#endif
    return old;
}
#endif
