/* The slice judge's trap: the runner has no console trap handler, so a trap instruction or a SIMD fault makes its
   vector no test. A port has its own (port/runtime/xbp_cpu.c) and does not build this file. */
#include "xb_rt.h"

#ifndef XBP_PORT
void xb_trap(XbCpu *c, u32 addr, u32 kind)
{
    (void)addr;
    (void)kind;
    xb_x87_stop(c, "a trap instruction");
}
#else
typedef int xb_trap_port_has_its_own;
#endif
