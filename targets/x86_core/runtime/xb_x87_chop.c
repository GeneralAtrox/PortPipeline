/* Win32 instantiation of the shared exact engine. The legacy IEEE helper
 * remains available for other ports with no host FP boundary contract.
 * Standalone probes link xb_x87.c separately and include the inline header. */
#ifdef W32_PORT
#define XB_X87_EXACT
#include "xb_rt.h"
#include "xb_x87_fast.h"
#define XB_X87_IEEE_H
#define ieee_op(c,op,a,b) xb_fast_op(c,op,a,b,0)
#include "xb_x87.c"
#else
typedef int xb_x87_header_only;
#endif
