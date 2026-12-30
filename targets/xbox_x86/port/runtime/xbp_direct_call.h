#ifndef XBP_DIRECT_CALL_H
#define XBP_DIRECT_CALL_H

#include "xbp.h"

enum { XBP_ENTER_TRACE = 1, XBP_ENTER_HANDLED = 2 };
int xbp_call_enter(XbCpu *c, u32 index, u32 target);
void xbp_call_leave(const XbCpu *c, u32 target, int trace);

#define XBP_DIRECT_CALL_SLOW(cpu, index, target, fn) do { \
    int xbp_trace = xbp_call_enter((cpu), (index), (target)); \
    if (!(xbp_trace & XBP_ENTER_HANDLED)) fn(cpu); \
    xbp_call_leave((cpu), (target), xbp_trace); \
} while (0)

extern u32 xbp_call_slow_mask, xbp_hook_count;
extern u32 *xbp_stack, xbp_depth, xbp_ring[64], xbp_ring_at, xbp_ntouched;
extern u8 *xbp_touched;
extern u64 xbp_calls;
void xbp_run_bound(XbCpu *cpu, const XbpFn *entry, u32 target);

/* The active fiber owns the stack. Keep attribution and counters even
 * without tracing. Never overwrite the outer 512 frames on recursion. */
#define XBP_BOUND_CALL(cpu, index, target, invoke, slow) do { \
    if (xbp_call_slow_mask || xbp_hook_count || xbp_depth >= 20000u) { \
        slow; \
    } else { \
        if (!xbp_touched[index]) xbp_touched[index] = 1, ++xbp_ntouched; \
        ++xbp_calls; \
        xbp_ring[xbp_ring_at++ & 63u] = (target); \
        if (xbp_depth < 512u) xbp_stack[xbp_depth] = (target); \
        ++xbp_depth; \
        invoke; \
        --xbp_depth; \
    } \
} while (0)

#define XBP_DIRECT_CALL(cpu, index, target, fn) \
    XBP_BOUND_CALL(cpu, index, target, fn(cpu), XBP_DIRECT_CALL_SLOW(cpu, index, target, fn))
#define XBP_LEAF_CALL(cpu, index, target, fn, leaf) \
    XBP_BOUND_CALL(cpu, index, target, leaf(cpu), XBP_DIRECT_CALL_SLOW(cpu, index, target, fn))
#define XBP_LIBC_CALL(cpu, index, target) \
    XBP_BOUND_CALL(cpu, index, target, xbp_libc(&xbp_fn_table[index], cpu), \
                   xbp_run_bound(cpu, &xbp_fn_table[index], target))

/* Only named cuts have immutable targets. Respect XBP_RUN and leave
 * indirect kernel imports to the dispatcher to read the current slot. */
#define XBP_CUT_CALL(cpu, index, target, role) do { \
    if (xbp_role_cut(role)) { \
        XBP_BOUND_CALL(cpu, index, target, xbp_role(&xbp_fn_table[index], cpu), \
                       xbp_run_bound(cpu, &xbp_fn_table[index], target)); \
    } else xbp_run_bound(cpu, &xbp_fn_table[index], target); \
} while (0)

#define XBP_CALLI(cpu, target, site) do { \
    static const XbpFn *xbp_hit; \
    u32 xbp_pc = (target); \
    if (!xbp_hit || xbp_hit->addr != xbp_pc) xbp_hit = xbp_find_fn(xbp_pc); \
    if (xbp_hit) xbp_run_bound(cpu, xbp_hit, xbp_pc); \
    else xb_calli(cpu, xbp_pc, site); \
} while (0)

/* Native units can pass many targets through one C helper. Share the
 * address cache across those sites. When the PC is constant the index
 * folds at compile time. The entry is immutable, the call state is live. */
#ifdef XBP_NATIVE_DISPATCH
extern const XbpFn *xbp_recent[8192];
static __forceinline const XbpFn *xbp_native_find(u32 pc)
{
    const XbpFn *f = xbp_recent[(pc ^ (pc >> 13)) & 8191u];
    return f && f->addr == pc ? f : xbp_find_fn(pc);
}

static __forceinline void xbp_native_call(XbCpu *c, u32 pc)
{
    const XbpFn *f = xbp_native_find(pc);
    if (!f) { xb_call(c, pc); return; }
    if (!f->fn || f->role
#if defined(XBP_LOAD_SURFACE) && XBP_LOAD_SURFACE
        || pc == XBP_LOAD_SURFACE
#endif
    ) { xbp_run_bound(c, f, pc); return; }
    u32 i = (u32)(f - xbp_fn_table);
    XBP_BOUND_CALL(c, i, pc, f->fn(c), xbp_run_bound(c, f, pc));
}

#define xbp_find_fn(pc) xbp_native_find(pc)
#define xb_call(c, pc) xbp_native_call((c), (pc))
#endif

#endif
