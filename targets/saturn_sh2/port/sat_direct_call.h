#ifndef SAT_DIRECT_CALL_H
#define SAT_DIRECT_CALL_H

#include "sat.h"

/* Generated bindings name the sole table row for the call's literal target. */
u32 sat_direct_call_sp(u32 target, const TcArgs *a, u32 sp, const SatFn *bound);
u32 sat_direct_ovl_call(u32 target, const TcArgs *a, u32 sp, const SatFn *bound);

#endif
