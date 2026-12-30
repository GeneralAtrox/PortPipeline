/* Constants and callees validated by xbp_xg.py, per linked instance. */
#ifndef XBP_XG_H
#define XBP_XG_H
#include "xbp_math.h"

enum { XG_INVERSE, XG_MULTIPLY, XG_EPSILON, XG_NORMALIZE, XG_COORD, XG_TRANSPOSE,
       XG_CTOR, XG_ROTX, XG_ROTY, XG_ROTZ };
typedef struct XbpXgCalls {
    u32 ready, length, epsilon, scale, scale_local, divide, divide_local, ctor, tail, finite;
} XbpXgCalls;

typedef struct XbpXg {
    u32 kind, pc, low, high, tiny, one, length, epsilon, scale, scale_local;
    u32 divide, divide_local, ctor, tail, finite;
    XbpXgCalls *calls;
} XbpXg;

int xbp_xg_run(XbCpu *c, const XbpXg *x, int publish);
void xbp_xg_inverse_writes(const XbCpu *c, XbpMathSpan *s);
void xbp_xg_multiply_writes(const XbCpu *c, XbpMathSpan *s);
void xbp_xg_epsilon_writes(const XbCpu *c, XbpMathSpan *s);
void xbp_xg_normalize_writes(const XbCpu *c, XbpMathSpan *s);
void xbp_xg_coord_writes(const XbCpu *c, XbpMathSpan *s);
#define xbp_xg_transpose_writes xbp_xg_multiply_writes
void xbp_xg_ctor_writes(const XbCpu *c, XbpMathSpan *s);
void xbp_xg_rotation_writes(const XbCpu *c, XbpMathSpan *s);
#define xbp_xg_rotx_writes xbp_xg_rotation_writes
#define xbp_xg_roty_writes xbp_xg_rotation_writes
#define xbp_xg_rotz_writes xbp_xg_rotation_writes
#endif
