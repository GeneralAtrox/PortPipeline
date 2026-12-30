/* USER32 text operations in the virtual US keyboard's fixed code pages. */
#include <windows.h>
#include "w32.h"

static u32 convert(u32 p,u32 q,u32 n,int wide,int to_oem)
{
    if (!p || !q || !n || n>0x100000) return w_error(87);
    WCHAR *text=malloc(2*n);
    if (!text) return w_error(8);
    int used;
    if (wide && to_oem) { memcpy(text,w_ptr(p,2*n,0),2*n); used=(int)n; }
    else used=MultiByteToWideChar(to_oem ? 1252 : 437,0,(char *)w_ptr(p,n,0),(int)n,text,(int)n);
    int ok=0;
    if (used && wide && !to_oem) {
        memcpy(w_ptr(q,2*n,1),text,2*(size_t)used); ok=1;
    } else if (used) ok=WideCharToMultiByte(to_oem ? 437 : 1252,0,text,used,
                                           (char *)w_ptr(q,n,1),(int)n,NULL,NULL);
    free(text); return ok ? 1 : w_error(1113);
}

static u32 change_case(u32 p,u32 n,int wide,int upper)
{
    if (!n || n>0x100000) return 0;
    DWORD flags=upper ? LCMAP_UPPERCASE : LCMAP_LOWERCASE;
    void *buf=w_ptr(p,wide ? 2*n : n,1);
    int count=wide ? LCMapStringW(1033,flags,buf,(int)n,buf,(int)n) :
                     LCMapStringA(1033,flags,buf,(int)n,buf,(int)n);
    return count ? (u32)count : w_error(GetLastError());
}

u32 w_text(WApi api,const u32 *a)
{
    u32 p=a[0],q=a[1];
    switch (api) {
    case A_CharNextW: return rd16(p) ? p+2 : p;
    case A_CharPrevW: return q>=p && q-p>=2 ? q-2 : p;
    case A_CharPrevA: return q>p ? q-1 : p;
    case A_CharUpperW: case A_CharLowerW:
        if (p<=65535) {
            WCHAR src=(WCHAR)p,dest=src;
            LCMapStringW(1033,api==A_CharUpperW ? LCMAP_UPPERCASE : LCMAP_LOWERCASE,&src,1,&dest,1);
            return dest;
        }
        change_case(p,(u32)wcslen(w_utf16(p)),1,api==A_CharUpperW); return p;
    case A_CharUpperBuffA: case A_CharLowerBuffA: return change_case(p,q,0,api==A_CharUpperBuffA);
    case A_CharUpperBuffW: case A_CharLowerBuffW: return change_case(p,q,1,api==A_CharUpperBuffW);
    case A_OemToCharW: return convert(p,q,(u32)strlen(w_str(p))+1,1,0);
    case A_CharToOemW: return convert(p,q,(u32)wcslen(w_utf16(p))+1,1,1);
    case A_CharToOemBuffA: case A_CharToOemBuffW: return convert(p,q,a[2],api==A_CharToOemBuffW,1);
    case A_OemToCharBuffA: case A_OemToCharBuffW: return convert(p,q,a[2],api==A_OemToCharBuffW,0);
    case A_IsCharAlphaA: case A_IsCharAlphaW: case A_IsCharAlphaNumericA: case A_IsCharAlphaNumericW:
    case A_IsCharLowerA: case A_IsCharLowerW: case A_IsCharUpperA: case A_IsCharUpperW: {
        WORD flags=0;
        WCHAR ch=(WCHAR)p;
        if (api==A_IsCharAlphaA || api==A_IsCharAlphaNumericA || api==A_IsCharLowerA || api==A_IsCharUpperA) {
            char b=(char)p;
            MultiByteToWideChar(1252,0,&b,1,&ch,1);
        }
        GetStringTypeW(CT_CTYPE1,&ch,1,&flags);
        if (api==A_IsCharLowerA || api==A_IsCharLowerW) return !!(flags&C1_LOWER);
        if (api==A_IsCharUpperA || api==A_IsCharUpperW) return !!(flags&C1_UPPER);
        if (api==A_IsCharAlphaA || api==A_IsCharAlphaW) return !!(flags&C1_ALPHA);
        return !!(flags&(C1_ALPHA|C1_DIGIT));
    }
    case A_GetKeyboardType: return p==0 ? 4 : p==2 ? 12 : 0;
    case A_GetKeyboardLayoutNameA: memcpy(w_ptr(p,9,1),"00000409",9); return 1;
    case A_GetKeyboardLayoutNameW: memcpy(w_ptr(p,18,1),L"00000409",18); return 1;
    case A_MapVirtualKeyW: case A_MapVirtualKeyExA: case A_MapVirtualKeyExW: return w_map_key(A_MapVirtualKeyA,a);
    default: return w_error(87);
    }
}
