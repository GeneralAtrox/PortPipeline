#ifndef SAT_DIRECT_CALL_H
#define SAT_DIRECT_CALL_H

#include "sat.h"

/* Direct calls bind the sole SatFn row, including its compiled native symbol.
 * Shared PCs always use ordinary resident lookup. The native row lacks the
 * generated translation's entry guard, even for a single overlay or tail. */
#ifdef SAT_NATIVE_COUNT
static __inline int sat_native_ready(const SatFn *f, int slave)
{
    if (f->guard && !sat_fn_resident(f)) return 0;
    if (slave && (f->flags & SAT_FN_MASTER_ONLY))
        port_exit("native_c: master-only function reached on slave", 1);
    if (sat_task_return && !(f->flags & SAT_FN_RESUMABLE))
        port_exit("native_c: missing sleeping-task continuation", 1);
    return 1;
}
#endif
u32 sat_direct_call_sp(u32 target, const TcArgs *a, u32 sp, const SatFn *bound);
u32 sat_direct_ovl_call(u32 target, const TcArgs *a, u32 sp, const SatFn *bound);

#endif
