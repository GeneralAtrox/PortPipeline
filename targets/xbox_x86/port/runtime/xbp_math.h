/* The original Xbox's side of the shared maths library (port/base/port_math.h; docs/MATHS_LIBRARY.md): whole library
 * functions answered by one shared routine. A body takes the CPU state at the function's entry, as the call left it,
 * and either answers it completely and returns 1, or returns 0 having written nothing, and the translation runs.
 *
 * Answered completely means every general register and flag, the x87's control, status and stack words, all guest
 * memory (the dead stack under the frame too, so that a saved state does not depend on the path taken) and the count of
 * backward jumps. XG checks also include XMM lanes and the values in empty physical x87 slots.
 *
 * The generator (tools/xbp_math_profile.py) renames the translation xb_tx_ADDR and writes an xb_fn_ADDR that calls
 * xbp_math_call. The path and the report are the recognised stretches' (xbp_nm.h; XBP_NATIVE_MATH). A body has the
 * same form as a handwritten rewrite's, int body(XbCpu *c), so one can serve as the other. */
#ifndef XBP_MATH_H
#define XBP_MATH_H
#include "xbp_nm.h"

enum { XBP_MATH_SPANS = 3, XBP_MATH_BYTES = 128 };

typedef struct XbpMathSpan {
    u32 addr, size;
} XbpMathSpan;

typedef struct XbpMathRoutine {
    int (*body)(XbCpu *c);
    /* All the memory the original may write, from the entry state: what a check compares. */
    void (*writes)(const XbCpu *c, XbpMathSpan s[XBP_MATH_SPANS]);
    /* In check mode only the translation may publish nested call bookkeeping. */
    int (*probe)(XbCpu *c);
} XbpMathRoutine;

extern const XbpMathRoutine xbp_math_d3dx_mat4_mul, xbp_math_d3dx_mat4_from_quat;
extern const XbpMathRoutine xbp_math_atan2f, xbp_math_ftol2, xbp_math_transform, xbp_math_transpose;
int xbp_ftol2_direct(XbCpu *c);
int xbp_math_ci(XbCpu *c, u32 op, u32 pc, u32 flag);
void xbp_math_ci_writes(const XbCpu *c, XbpMathSpan *s);
extern u32 xbp_math_why; /* why the last body refused: NX_FCW and so on */

/* __math_exit pops the complete stack word into EDX. Only the low
 * half participates in CMP. The equal branch leaves the x87 untouched. */
static __forceinline int xbp_exit_body(XbCpu *c)
{
    u32 saved;
    if (!nx_span(c->esp, 4)) { xbp_math_why = NX_MEMORY; return 0; }
    memcpy(&saved, nx_host(c->esp), 4);
    if ((saved & 65535u) != 0x27fu) { xbp_math_why = NX_FCW; return 0; }
    c->eax = (c->eax & 0xffff0000u) | 0x27fu;
    c->edx = saved;
    c->cf = c->af = c->of = c->sf = 0;
    c->zf = c->pf = 1;
    c->esp += 8;
    return 1;
}

static inline void xbp_exit_writes(const XbCpu *c, XbpMathSpan *s) { (void)c; (void)s; }

/* Both paths from the same entry state, compared; the translation's answer is kept. */
void xbp_math_check(XbpNmStat *m, XbCpu *c, const XbpMathRoutine *r, void (*tx)(XbCpu *c));

static __forceinline void xbp_math_call(XbpNmStat *m, XbCpu *c, const XbpMathRoutine *r, void (*tx)(XbCpu *c),
                                        int fallback)
{
    u64 t = 0;
    u32 path = xbp_nm_path(m, &t, fallback, c->fcw);
    if (path == NXR_CHECK) {
        xbp_math_check(m, c, r, tx);
        return;
    }
    if (path & 1u) {
        /* The generated call passes a constant routine address. Keep the
         * short conversion a direct call, including without LTCG. */
        if (r == &xbp_math_ftol2 ? xbp_ftol2_direct(c) : r->body(c)) {
            xbp_nm_done(m, path, t);
            return;
        }
        m->s.why[xbp_math_why]++;
    }
    tx(c);
    if (path == NXR_TX_TIMED) xbp_nx_time(&m->s, 1u, __rdtsc() - t);
}
#endif
