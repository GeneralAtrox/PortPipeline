#ifndef XBP_DIRECT_CALL_H
#define XBP_DIRECT_CALL_H

#include "xb_rt.h"

enum { XBP_ENTER_TRACE = 1, XBP_ENTER_HANDLED = 2 };
int xbp_call_enter(XbCpu *c, u32 index, u32 target);
void xbp_call_leave(const XbCpu *c, u32 target, int trace);

#define XBP_DIRECT_CALL(cpu, index, target, fn) do { \
    int xbp_trace = xbp_call_enter((cpu), (index), (target)); \
    if (!(xbp_trace & XBP_ENTER_HANDLED)) fn(cpu); \
    xbp_call_leave((cpu), (target), xbp_trace); \
} while (0)

#endif
