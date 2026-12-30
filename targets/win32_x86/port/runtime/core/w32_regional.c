/* The same UTC, en-US and C: namespace as the ANSI startup APIs. */
#include "w32_files.h"
#include "w32_loader.h"

static u32 copy_w(u32 dest,u32 cap,const WCHAR *text)
{
    u32 n=(u32)wcslen(text)+1;
    if (cap<n) return n;
    memmove(w_ptr(dest,2*n,1),text,2*n);
    return n-1;
}

static u32 format_number(WApi api,const u32 *a)
{
    int wide=api==A_GetNumberFormatW || api==A_GetCurrencyFormatW;
    int money=api==A_GetCurrencyFormatA || api==A_GetCurrencyFormatW;
    u32 n=a[5],flags=a[1]|LOCALE_NOUSEROVERRIDE;
    if (n>65536 || !a[2] || (n && !a[4])) return w_error(87);
    if (a[3]) return w_error(50); /* no PE32 custom formatting record */
    LCID id=a[0]==0x400 || a[0]==0x800 ? 1033 : a[0];
    void *out=n ? w_ptr(a[4],wide ? 2*n : n,1) : NULL;
    int count;
    if (wide) {
        const WCHAR *s=w_utf16(a[2]);
        count=money ? GetCurrencyFormatW(id,flags,s,NULL,out,(int)n) :
                      GetNumberFormatW(id,flags,s,NULL,out,(int)n);
    } else {
        const char *s=w_str(a[2]);
        count=money ? GetCurrencyFormatA(id,flags,s,NULL,out,(int)n) :
                      GetNumberFormatA(id,flags,s,NULL,out,(int)n);
    }
    return count ? (u32)count : w_error(GetLastError());
}

static u32 timezone(WApi api,const u32 *a)
{
    TIME_ZONE_INFORMATION zone={0};
    SYSTEMTIME src,dst;
    if (!a[1] || !a[2]) return w_error(87);
    if (a[0]) memcpy(&zone,w_ptr(a[0],sizeof zone,0),sizeof zone);
    memcpy(&src,w_ptr(a[1],sizeof src,0),sizeof src);
    BOOL ok=api==A_SystemTimeToTzSpecificLocalTime ? SystemTimeToTzSpecificLocalTime(&zone,&src,&dst) :
        TzSpecificLocalTimeToSystemTime(&zone,&src,&dst);
    if (!ok) return w_error(GetLastError());
    memcpy(w_ptr(a[2],sizeof dst,1),&dst,sizeof dst); return 1;
}

static u32 temp_name(const u32 *a)
{
    u32 path=w_narrow(a[0]),prefix=w_narrow(a[1]);
    if (!path || !prefix || !a[3]) return w_error(87);
    u32 alloc[]={0,260},tmp=w_heap(A_GlobalAlloc,alloc);
    if (!tmp) return w_error(8);
    u32 args[]={path,prefix,a[2],tmp};
    u32 id=w_path_api(A_GetTempFileNameA,args);
    if (id) {
        WCHAR name[260];
        if (!MultiByteToWideChar(1252,0,w_str(tmp),-1,name,260)) id=w_error(123);
        else copy_w(a[3],260,name);
    }
    w_heap(A_GlobalFree,&tmp); return id;
}

u32 w_regional(WApi api,const u32 *a)
{
    u32 p=a[0],q=a[1],r=a[2];
    switch (api) {
    case A_MoveFileExW: {
        u32 args[]={w_narrow(p),w_narrow(q),r};
        return args[0] && args[1] ? w_journal(A_MoveFileExA,args,w_file) : w_error(123);
    }
    case A_GlobalAddAtomW: case A_GlobalFindAtomW: {
        u32 args[]={p<=65535 ? p : w_narrow(p),0,0};
        if (p && !args[0]) return w_error(87);
        return w_classic(api==A_GlobalAddAtomW ? A_GlobalAddAtomA : A_GlobalFindAtomA,args);
    }
    case A_GlobalGetAtomNameW: {
        if (!q || !r) return 0;
        u32 args[]={p,w_thread->cpu.esp-256,256};
        u32 n=w_classic(A_GlobalGetAtomNameA,args);
        if (n>=r) n=r-1;
        if (n) MultiByteToWideChar(1252,0,w_str(args[1]),(int)n,(WCHAR *)w_ptr(q,2*n,1),(int)n);
        wr16(q+2*n,0); return n;
    }
    case A_GetStartupInfoW: return w_os(A_GetStartupInfoA,a);
    case A_GetNativeSystemInfo: return w_platform(A_GetSystemInfo,a);
    case A_GetUserDefaultUILanguage: case A_GetSystemDefaultUILanguage: case A_GetSystemDefaultLCID: return 1033;
    case A_GetUserDefaultLocaleName: case A_GetSystemDefaultLocaleName:
        if (!q) return 6;
        if ((s32)q<6) return w_error(122);
        copy_w(p,q,L"en-US"); return 6;
    case A_AreFileApisANSI: return 1;
    case A_GetSystemWindowsDirectoryA: return w_extended(A_GetWindowsDirectoryA,a);
    case A_GetWindowsDirectoryW: case A_GetSystemWindowsDirectoryW: return copy_w(p,q,L"" GUEST_ROOT "Windows");
    case A_GetTempPathW: return copy_w(q,p,L"" GUEST_ROOT "Temp\\");
    case A_GetShortPathNameW: case A_GetLongPathNameW: return p ? copy_w(q,r,w_utf16(p)) : w_error(87);
    case A_GetTempFileNameW: return temp_name(a);
    case A_FindFirstFileExW: {
        u32 args[]={w_narrow(p),q,r,a[3],a[4],a[5]};
        if (!args[0] || !r) { w_error(87); return UINT32_MAX; }
        return w_wide_find(api,args);
    }
    case A_GetVolumePathNameA: case A_GetVolumePathNameW: {
        int wide=api==A_GetVolumePathNameW;
        char path[260],input[1024];
        if (!p || !q || (wide && !w_narrow_into(p,input))) return w_error(87);
        if (!w_resolve_file(path,wide ? input : w_str(p))) return w_error(123);
        if (r<4) return w_error(234);
        for (u32 i=0;i<4;++i) {
            u32 ch=i==3 ? 0 : (u8)path[i];
            if (wide) wr16(q+2*i,ch); else wr8(q+i,ch);
        }
        return 1;
    }
    case A_EnumSystemLocalesW: {
        if (!p) return w_error(87);
        u32 text=w_alloc(18);
        copy_w(text,9,L"00000409"); w_callback(p,&text,1,0); return 1;
    }
    case A_GetLocaleInfoEx: case A_LCMapStringEx: case A_CompareStringEx: {
        u32 id=p ? LocaleNameToLCID(w_utf16(p),0) : 1033;
        if (!id) return w_error(87);
        u32 args[]={id,q,r,a[3],a[4],a[5]};
        return w_nls(api==A_GetLocaleInfoEx ? A_GetLocaleInfoW :
                     api==A_LCMapStringEx ? A_LCMapStringW : A_CompareStringW,args);
    }
    case A_GetStringTypeExW: return w_nls(A_GetStringTypeW,a+1);
    case A_FoldStringA: case A_FoldStringW: {
        int wide=api==A_FoldStringW;
        if (!q || !r || (r!=UINT32_MAX && r>0x100000) || a[4]>0x100000) return w_error(87);
        const void *src=r!=UINT32_MAX ? (const void *)w_ptr(q,wide ? r*2 : r,0) :
                        wide ? (const void *)w_utf16(q) : (const void *)w_str(q);
        void *dst=a[4] ? w_ptr(a[3],wide ? 2*a[4] : a[4],1) : NULL;
        int n=wide ? FoldStringW(p,src,(int)r,dst,(int)a[4]) : FoldStringA(p,src,(int)r,dst,(int)a[4]);
        return n ? (u32)n : w_error(GetLastError());
    }
    case A_GetNumberFormatA: case A_GetNumberFormatW:
    case A_GetCurrencyFormatA: case A_GetCurrencyFormatW: return format_number(api,a);
    case A_SystemTimeToTzSpecificLocalTime: case A_TzSpecificLocalTimeToSystemTime: return timezone(api,a);
    default: return w_error(87);
    }
}
