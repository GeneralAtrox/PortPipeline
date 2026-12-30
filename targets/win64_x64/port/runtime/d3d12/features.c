/* Optional services only. No accounts, ownership, uploads or hardware claims. */
#include "w64.h"
#include "inert.h"

u64 w_vendor(Machine *m,const char *name)
{
    u64 b=A(1);
    if(*name=='?'){
        /* REDGalaxy has no account, launcher or cloud backend, so every call
           reports an error. Games do not test every interface for null. */
        if(strstr(name,"?GetError@")) return w_inert(m,INERT_ERROR);
        if(strstr(name,"?User@")) return w_inert(m,INERT_USER);
        if(!strstr(name,"?Init@") && !strstr(name,"?Shutdown@") && !strstr(name,"?ProcessData@"))
            return w_inert(m,INERT_ANY);
        return 0; /* void lifecycle calls */
    }
    if(IS("agsGetVersionNumber")) return 0;
    if(IS("agsInitialize") && A(2)) PUT(A(2),8,0);
    if(!strncmp(name,"ags",3)) return 2; /* AGS_INVALID_ARGS / unavailable */
    if(IS("ffxQuery") && b && GET(b,8)==4 && GET(b+32,8)){
        /* The versions of an effect. The loader always lists one, and a game
           reads the first without testing the count. */
        u64 count=GET(b+32,8),ids=GET(b+40,8),names=GET(b+48,8);
        int room=!ids && !names?0:GET(count,8)>0;
        PUT(count,8,1);
        if(room && ids) PUT(ids,8,0);
        if(room && names) PUT(names,8,w_inert(m,INERT_VERSION));
        return 0;
    }
    if(!strncmp(name,"ffx",3)) return 1;
    if(!strncmp(name,"GFSDK_Aftermath_",16)) return 0xbad00000u;
    if(!strncmp(name,"GFSDK_SSAO_",11)) return 1;
    if(!strncmp(name,"sl",2)){
        if(IS("slIsFeatureLoaded") && A(1)) PUT(A(1),1,0);
        if(IS("slGetNewFrameToken") && A(0)) PUT(A(0),8,0);
        if(IS("slGetFeatureFunction") && A(2)) PUT(A(2),8,0);
        return 1;
    }
    if(IS("xessD3D12CreateContext") || IS("xellD3D12CreateContext") ||
       IS("xefgSwapChainD3D12CreateContext")){
        if(A(1)) PUT(A(1),8,0);
    }
    return 0xffffffffu; /* unsupported device */
}
