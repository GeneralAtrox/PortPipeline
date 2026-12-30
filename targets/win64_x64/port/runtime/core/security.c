/* SSPI without security packages. A TLS client needs the function table to
   initialise; no credential or context can be created, so no session opens. */
#include "w64.h"

enum { NENTRY=28 };
#define SECPKG_MISSING 0x80090305u

u64 w_security_lookup(const char *name)
{
    return IS("InitSecurityInterfaceA") || IS("InitSecurityInterfaceW")?SECPROC:0;
}

u64 w_security(Machine *m,u32 method)
{
    if(method) return SECPKG_MISSING;
    u64 a=m->d.security;
    if(!a){
        a=m->d.security=w_alloc(m,8+8*NENTRY);
        if(!a) return 0;
        PUT(a,8,1); /* SECURITY_SUPPORT_PROVIDER_INTERFACE_VERSION */
        for(u32 k=0;k<NENTRY;k++) PUT(a+8+8*k,8,SECPROC+8+8*k);
    }
    return a;
}
