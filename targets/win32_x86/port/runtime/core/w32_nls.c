#include <windows.h>
#include "w32.h"

/* Fixed US English guest. Pass only checked spans, with counts in the
 * guest API's units. Windows wchar_t is also a UTF-16 code unit. */
static UINT page(u32 cp)
{
    return cp==CP_ACP || cp==CP_THREAD_ACP ? 1252 : cp==CP_OEMCP ? 437 : cp;
}

static void *src(u32 va,u32 n,int wide)
{
    if (n==UINT32_MAX) {
        if (!wide) return (void *)w_str(va);
        for (n=1;n<=65536;++n) if (!rd16(va+2*(n-1))) break;
        if (n>65536) w_fail("wide string",va);
    }
    if (n>0x3fffffff) w_fail("string length",n);
    return w_ptr(va,(n ? n : 1)*(wide ? 2u : 1u),0);
}

static void *dst(u32 va,u32 n,int wide)
{
    if (n>0x3fffffff) w_fail("string capacity",n);
    return n ? w_ptr(va,n*(wide ? 2u : 1u),1) : NULL;
}

static LCID locale(u32 id)
{
    return !id || id==LOCALE_USER_DEFAULT || id==LOCALE_SYSTEM_DEFAULT ? 0x409 : id;
}

u32 w_nls(WApi api,const u32 *a)
{
    int n;
    switch (api) {
    case A_GetACP: return 1252;
    case A_GetOEMCP: return 437;
    case A_GetCPInfo: {
        CPINFO info={0};
        if (!GetCPInfo(page(a[0]),&info)) return w_error(GetLastError());
        memcpy(w_ptr(a[1],sizeof info,1),&info,sizeof info);
        return 1;
    }
    case A_MultiByteToWideChar:
        n=MultiByteToWideChar(page(a[0]),a[1],src(a[2],a[3],0),(int)a[3],
                              dst(a[4],a[5],1),(int)a[5]); break;
    case A_WideCharToMultiByte: {
        BOOL used=FALSE;
        n=WideCharToMultiByte(page(a[0]),a[1],src(a[2],a[3],1),(int)a[3],
                              dst(a[4],a[5],0),(int)a[5],a[6] ? (char *)w_ptr(a[6],2,0) : NULL,
                              a[7] ? &used : NULL);
        if (a[7]) wr32(a[7],(u32)used);
        break;
    }
    case A_CompareStringA:
        n=CompareStringA(locale(a[0]),a[1],src(a[2],a[3],0),(int)a[3],src(a[4],a[5],0),(int)a[5]); break;
    case A_CompareStringW:
        n=CompareStringW(locale(a[0]),a[1],src(a[2],a[3],1),(int)a[3],src(a[4],a[5],1),(int)a[5]); break;
    case A_LCMapStringA:
        n=LCMapStringA(locale(a[0]),a[1],src(a[2],a[3],0),(int)a[3],dst(a[4],a[5],0),(int)a[5]); break;
    case A_LCMapStringW:
        n=LCMapStringW(locale(a[0]),a[1],src(a[2],a[3],1),(int)a[3],
                       dst(a[4],a[5],!(a[1]&LCMAP_SORTKEY)),(int)a[5]); break;
    case A_GetStringTypeA: {
        char *p=src(a[2],a[3],0);
        u32 len=a[3]==UINT32_MAX ? (u32)strlen(p)+1 : a[3];
        if (!len) return w_error(87);
        n=GetStringTypeA(locale(a[0]),a[1],p,(int)a[3],dst(a[4],len,1)); break;
    }
    case A_GetStringTypeW: {
        wchar_t *p=src(a[1],a[2],1);
        u32 len=a[2]==UINT32_MAX ? (u32)wcslen(p)+1 : a[2];
        if (!len) return w_error(87);
        n=GetStringTypeW(a[0],p,(int)a[2],dst(a[3],len,1)); break;
    }
    case A_GetLocaleInfoA:
        n=GetLocaleInfoA(locale(a[0]),a[1]|LOCALE_NOUSEROVERRIDE,dst(a[2],a[3],0),(int)a[3]); break;
    case A_GetLocaleInfoW:
        n=GetLocaleInfoW(locale(a[0]),a[1]|LOCALE_NOUSEROVERRIDE,dst(a[2],a[3],1),(int)a[3]); break;
    default: w_fail("NLS API",api);
    }
    return n ? (u32)n : w_error(GetLastError());
}
