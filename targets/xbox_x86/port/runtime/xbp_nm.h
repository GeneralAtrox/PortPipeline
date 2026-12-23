/* Native maths routines in the game's own functions (tools/xbp_native_math.py): a recognised stretch (a 4x4 matrix
 * product today) is answered by the shared maths library (ml_math.h beside it) under the original Xbox's exactness
 * profile, ML_X87_PC53. The generator writes the stretch twice: the native copy and the translation unchanged. On entry
 * the path is chosen like the native x87 regions' (xbp_nxr.h): measured, always native, translated, or check (both,
 * compared, differences counted). The native copy answers only when exact and writes nothing before it knows that. */
#ifndef XBP_NM_H
#define XBP_NM_H
#include "xbp_nxr.h"
#include "ml_math.h"

typedef struct XbpNmStat {
    XbpNxStat s;
    u64 diffs;
    struct XbpNmStat *next;
} XbpNmStat;

extern u32 xbp_nm_fcw_last;
extern u64 *xbp_nm_fcw_hits;
u32 xbp_nm_slow(XbpNmStat *m, u64 *t, int fallback);
void xbp_nm_fcw(u32 fcw);
void xbp_nm_diff(XbpNmStat *m, u32 what, u32 got, u32 want);

/* The path for this entry; also counts the x87 control word every entry runs under (the precision-control finding). */
static __forceinline u32 xbp_nm_path(XbpNmStat *m, u64 *t, int fallback, u32 fcw)
{
    m->s.calls++;
    if (fcw == xbp_nm_fcw_last) ++*xbp_nm_fcw_hits;
    else xbp_nm_fcw(fcw);
    if (m->s.pick == NX_PICK_NATIVE) return NXR_NATIVE;
    if (m->s.pick == NX_PICK_TX) return NXR_TX;
    return xbp_nm_slow(m, t, fallback);
}

/* ML_X87_PC53 holds: precision 53 bits, round to nearest, every exception masked; and the slots the stretch pushes
 * into (bit d of mask: d below TOP) are empty, as the translation's pushes require. */
static __forceinline int xbp_nm_x87_ready(const XbCpu *c, XbpNmStat *m, u32 mask)
{
    if ((c->fcw & 0xf3fu) != 0x23fu) return m->s.why[NX_FCW]++, 0;
    for (u32 d = 1; d <= 8u; d++)
        if (((mask >> d) & 1u) && !((c->fempty >> ((c->ftop - d) & 7u)) & 1u)) return m->s.why[NX_STACK]++, 0;
    return 1;
}

static __forceinline u32 xbp_nm_bits(float f)
{
    u32 b;
    memcpy(&b, &f, 4);
    return b;
}

/* A binary64 normal or zero as the x87 register the translation leaves. */
static __forceinline XbF80 xbp_nm_80(double d)
{
    u64 bits;
    XbF80 v;
    memcpy(&bits, &d, 8);
    v.se = (u32)(bits >> 48) & 0x8000u;
    v.sig = 0;
    if (bits << 1) {
        v.se |= 15360u + ((u32)(bits >> 52) & 2047u);
        v.sig = (bits << 11) | (1ull << 63);
    }
    return v;
}

static __forceinline void xbp_nm_done(XbpNmStat *m, u32 path, u64 t)
{
    m->s.native++;
    if (path == NXR_NATIVE_TIMED) xbp_nx_time(&m->s, 0u, __rdtsc() - t);
}

static __forceinline void xbp_nm_cmp(XbpNmStat *m, u32 what, u32 got, u32 want)
{
    if (got != want) xbp_nm_diff(m, what, got, want);
}

static __forceinline void xbp_nm_cmp80(XbpNmStat *m, int slot, XbF80 got, XbF80 want)
{
    if (got.sig != want.sig || (got.se & 0xffffu) != (want.se & 0xffffu))
        xbp_nm_diff(m, 0xf80u + ((u32)slot & 7u), (u32)(got.sig >> 32), (u32)(want.sig >> 32));
}

static __forceinline void xbp_nm_checked(XbpNmStat *m) { m->s.checked++; }
#endif
