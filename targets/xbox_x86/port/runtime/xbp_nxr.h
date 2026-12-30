/* Native x87 regions of the game's own functions (tools/xbp_native_x87.py). A region is a stretch of a translated
 * function with x87 work and no call: entered only at its top, left by its jumps out or by falling off its end. The
 * generator writes it twice in the same function: a native copy (xbp_nx.h's double model, every guest write logged)
 * and the translation unchanged. On entry the path is chosen (xbp_nxr_path); a native copy that cannot answer exactly
 * undoes its writes, restores the registers it saved on entry and runs the translation from the region's top. Every
 * exit of the native copy commits the x87 state to XbCpu first. Check mode runs both copies on every entry and compares
 * the whole state at the exit (xbp_nx.c). */
#ifndef XBP_NXR_H
#define XBP_NXR_H
#include "xbp_nx.h"

/* XB_SAVE/LOAD touch only the guest integer register file. The x87 stack
 * remains speculative in Nx until commit. Only check mode snapshots XbCpu. */
typedef struct NxRegs {
    u32 eax, ecx, edx, ebx, esp, ebp, esi, edi, cf, pf, af, zf, sf, of, df;
} NxRegs;
typedef char NxRegsFit[sizeof(NxRegs) <= 64 ? 1 : -1];

enum { NXR_TX, NXR_NATIVE, NXR_TX_TIMED, NXR_NATIVE_TIMED, NXR_CHECK = 5, NXR_CHECKING = 6 };

extern int xbp_nxr_mode; /* -1 not read yet, 0 off, 1 on (measured), 2 check, 3 native (always) */
u32 xbp_nxr_slow(XbpNxStat *s, u64 *t, int fallback);
void xbp_nxr_check_in(const XbCpu *c, const NxRegs *regs);
void xbp_nxr_check_native(XbpNxStat *s, u32 exit, XbCpu *c, Nx *x, const NxRegs *regs);
void xbp_nxr_check_tx(XbpNxStat *s, u32 exit, const XbCpu *c, const NxRegs *regs);

/* Odd results run the native copy. */
static __forceinline u32 xbp_nxr_path(XbpNxStat *s, u64 *t, int fallback)
{
    if (s->pick == NX_PICK_NATIVE) return NXR_NATIVE;
    if (s->pick == NX_PICK_TX) return NXR_TX;
    return xbp_nxr_slow(s, t, fallback);
}

#endif
