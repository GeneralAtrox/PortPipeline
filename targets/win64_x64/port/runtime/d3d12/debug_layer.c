/* No guest DXGI debug queue or live-object reporting interface. */
#include "w64.h"
u64 w_debug_layer(Machine *m,const char *name)
{
    (void)name;
    if(!A(2)) return 0x80004003u;
    PUT(A(2),8,0);
    if(U(0) || !A(1)) return 0x80070057u;
    return 0x887a002du; /* DXGI_ERROR_SDK_COMPONENT_MISSING */
}
