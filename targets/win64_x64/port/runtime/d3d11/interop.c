/* The two WARP bridges have independent devices, queues and resource
   registries. Until they share ownership, 11-on-12 cannot wrap a resource.
   Do not create an unrelated D3D11 device or inspect a guest COM pointer. */
#include "w64.h"
u64 w_interop(Machine *m,const char *name)
{
    (void)name;
    if(A(7)) PUT(A(7),8,0);
    if(A(8)) PUT(A(8),8,0);
    if(A(9)) PUT(A(9),4,0);
    if(!A(0) || (U(3) && !A(2)) || (U(5) && !A(4))) return 0x80070057u;
    return 0x887a0004u; /* DXGI_ERROR_UNSUPPORTED */
}
