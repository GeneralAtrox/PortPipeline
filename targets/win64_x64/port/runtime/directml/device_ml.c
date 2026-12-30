/* Windows SDK 10.0.28000.0 DirectML.h, x64 DirectML.dll ordinal 1.
   A D3D12 service alone supplies no IDMLDevice implementation. */
#include "w64.h"

u64 w_directml(Machine *m,const char *name)
{
    if(!IS("directml#1")) return 0x80004001;
    u64 out=A(3);
    if(out){
        if(!w_try_ptr(m,out,8,1)) return 0x80004003;
        PUT(out,8,0);
    }
    if(!A(0) || !w_try_ptr(m,A(2),16,0)) return 0x80070057;
    return 0x887a0004; /* DXGI_ERROR_UNSUPPORTED, including capability probes */
}
