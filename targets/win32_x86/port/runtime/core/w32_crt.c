/* System MSVCRT only. Guest CRT DLLs retain their original exports.
 * Pointer values, arrays of function pointers and exit lists stay in PE32. */
#include "w32.h"
#include <ctype.h>
#include <wctype.h>
#include <wchar.h>
#include <time.h>

WHandler w_crt_io;

u32 w_crt_export(const char *name)
{
    static const char *const vars[]={"_osver","_winmajor","_winminor","_adjust_fdiv"};
    for (u32 i=0;i<4;++i) if (!strcmp(vars[i],name)) return 0x20000000u+4*i;
    if (!strcmp(name,"??2@YAPAXI@Z")) return 0x90000000u|A_crt_new;
    if (!strcmp(name,"??3@YAXPAX@Z")) return 0x90000000u|A_crt_delete;
    if (!strcmp(name,"??1type_info@@UAE@XZ")) return 0x90000000u|A_crt_type_dtor;
    if (!strcmp(name,"?terminate@@YAXXZ")) return 0x90000000u|A_crt_terminate;
    return 0;
}

static u32 resize(u32 p,u32 bytes,int clear)
{
    u32 a[]={w_heap(A_GetProcessHeap,NULL),clear ? 8u : 0u,p,bytes};
    if (!p) { a[2]=bytes; return w_heap(A_HeapAlloc,a); }
    if (bytes) return w_heap(A_HeapReAlloc,a);
    w_heap(A_HeapFree,a); return 0;
}

static u32 append_exit(u32 fn,u32 begin,u32 end)
{
    if (!begin || !end || !fn) return 0;
    u32 base=rd32(begin),n=rd32(end)-base;
    if (n>65536 || n%4) return 0;
    u32 p=resize(base,n+4,0);
    if (!p) return 0;
    wr32(p+n,fn); wr32(begin,p); wr32(end,p+n+4); return fn;
}

static u32 order(WApi api,const u32 *a)
{
    int search=api==A_bsearch;
    u32 base=a[search],count=a[search+1],size=a[search+2],fn=a[search+3];
    if (!size || !count || !fn || count>UINT32_MAX/size || !w_span(base,count*size,!search)) return 0;
    if (search) {
        u32 lo=0,hi=count;
        while (lo<hi) {
            u32 mid=lo+(hi-lo)/2,pair[]={a[0],base+mid*size};
            s32 result=(s32)w_callback(fn,pair,2,1);
            if (!result) return pair[1];
            if (result<0) hi=mid; else lo=mid+1;
        }
        return 0;
    }
    /* Heap sort keeps comparator arguments inside the original array. */
    u32 first=count/2;
    while (count>1) {
        u32 i;
        if (first) i=--first;
        else {
            --count;
            for (u32 j=0;j<size;++j) {
                u32 x=base+j,y=x+count*size,v=rd8(x);
                wr8(x,rd8(y)); wr8(y,v);
            }
            i=0;
        }
        while (i<count/2) {
            u32 child=2*i+1,pair[]={base+child*size,base+(child+1)*size};
            if (child+1<count && (s32)w_callback(fn,pair,2,1)<0) ++child;
            pair[0]=base+i*size; pair[1]=base+child*size;
            if ((s32)w_callback(fn,pair,2,1)>=0) break;
            for (u32 j=0;j<size;++j) {
                u32 v=rd8(pair[0]+j);
                wr8(pair[0]+j,rd8(pair[1]+j)); wr8(pair[1]+j,v);
            }
            i=child;
        }
    }
    return 0;
}

static u32 bounded(WApi api,u32 p,u32 q,u32 n)
{
    u32 step=api==A_wcsncmp || api==A_wcsncpy || api==A_wcsncat || api==A__wcsnicmp ? 2 : 1;
    int cat=api==A_wcsncat || api==A_strncat,copy=api==A_wcsncpy || api==A_strncpy;
    u32 dest=p;
    if (cat) dest+=step==1 ? (u32)strlen(w_str(p)) : 2*(u32)wcslen(w_utf16(p));
    for (u32 i=0;i<n;++i) {
        u32 v=step==1 ? rd8(q) : rd16(q);
        if (cat || copy) {
            if (step==1) wr8(dest,v); else wr16(dest,v);
            if (cat && !v) return p;
        } else {
            u32 x=step==1 ? rd8(dest) : rd16(dest);
            if (api==A__wcsnicmp || api==A__memicmp) { x=towlower((wint_t)x); v=towlower((wint_t)v); }
            if (x!=v) return x-v;
            if (!v && api!=A__memicmp) return 0;
        }
        dest+=step;
        if (v || !copy) q+=step;
    }
    if (cat) { if (step==1) wr8(dest,0); else wr16(dest,0); }
    return cat || copy ? p : 0;
}

u32 w_crt(WApi api,const u32 *a)
{
    u32 p=a[0],q=a[1],r=a[2];
    switch (api) {
    case A_crt_type_dtor: return 0;
    case A_crt_terminate: case A__purecall:
        w_diagnostic(api==A__purecall ? "pure virtual call" : "CRT terminate",w_thread->site,3);
        w_finish(3);
    case A___CxxFrameHandler: case A__except_handler3: return 1; /* continue search */
    case A__CxxThrowException: {
        u32 args=w_alloc(12),raise[]={0xe06d7363,1,3,args};
        wr32(args,0x19930520); wr32(args+4,p); wr32(args+8,q);
        return w_os(A_RaiseException,raise);
    }
    case A__initterm:
        if (q-p>0x100000 || (q-p)%4) return w_error(87);
        for (;p<q;p+=4) if (rd32(p)) w_callback(rd32(p),NULL,0,1);
        return 0;
    case A___dllonexit: return append_exit(p,q,r);
    case A__onexit: return append_exit(p,0x20000010,0x20000014);
    case A_crt_new: case A_malloc: return resize(0,p,0);
    case A_calloc: return p && q>UINT32_MAX/p ? 0 : resize(0,p*q,1);
    case A_free: case A_crt_delete: return p ? resize(p,0,0) : 0;
    case A_realloc: return resize(p,q,0);
    case A_memmove:
        if (r) memmove(w_ptr(p,r,1),w_ptr(q,r,0),r);
        return p;
    case A_qsort: case A_bsearch: return order(api,a);
    case A__wcsdup: {
        u32 bytes=2*((u32)wcslen(w_utf16(p))+1),dest=resize(0,bytes,0);
        if (dest) memcpy(w_ptr(dest,bytes,1),w_ptr(p,bytes,0),bytes);
        return dest;
    }
    case A__itoa: case A__ltoa: {
        char text[35];
        if (r<2 || r>36 || _itoa_s((s32)p,text,sizeof text,(int)r)) return 0;
        u32 n=(u32)strlen(text)+1;
        memcpy(w_ptr(q,n,1),text,n); return q;
    }
    case A__strlwr:
        for (u32 i=p;rd8(i);++i) wr8(i,(u32)tolower((int)rd8(i)));
        return p;
    case A__wcslwr:
        for (u32 i=p;rd16(i);i+=2) wr16(i,towlower((wint_t)rd16(i)));
        return p;
    case A_tolower: return p>255 ? p : (u32)tolower((int)p);
    case A_towlower: return towlower((wint_t)p);
    case A_isspace: return p<=255 && isspace((int)p);
    case A_iswprint: return !!iswprint((wint_t)p);
    case A_iswspace: return !!iswspace((wint_t)p);
    case A_iswxdigit: return !!iswxdigit((wint_t)p);
    case A_atol: return (u32)strtol(w_str(p),NULL,10);
    case A_wcstol: {
        wchar_t *end;
        const wchar_t *s=w_utf16(p);
        if (r==1 || r>36) return 0;
        u32 value=(u32)wcstol(s,&end,(int)r);
        if (q) wr32(q,p+2*(u32)(end-s));
        return value;
    }
    case A__mbscmp: return (u32)strcmp(w_str(p),w_str(q));
    case A__mbsicmp: case A__stricmp: return (u32)_stricmp(w_str(p),w_str(q));
    case A__wcsicmp: return (u32)_wcsicmp(w_utf16(p),w_utf16(q));
    case A_strncat: case A_strncpy: case A_strncmp: case A_wcsncat: case A_wcsncpy:
    case A_wcsncmp: case A__wcsnicmp: case A__memicmp: return bounded(api,p,q,r);
    case A_strchr: case A_strstr: {
        const char *s=w_str(p),*at=api==A_strchr ? strchr(s,(int)q) : strstr(s,w_str(q));
        return at ? p+(u32)(at-s) : 0;
    }
    case A_wcschr: case A_wcsrchr: case A_wcsstr: {
        const wchar_t *s=w_utf16(p),*at=api==A_wcschr ? wcschr(s,(wchar_t)q) :
            api==A_wcsrchr ? wcsrchr(s,(wchar_t)q) : wcsstr(s,w_utf16(q));
        return at ? p+2*(u32)(at-s) : 0;
    }
    case A_time: {
        u32 ft=w_thread->cpu.esp-16;
        w_extended(A_GetSystemTimeAsFileTime,&ft);
        u64 ticks=((u64)rd32(ft+4)<<32)|rd32(ft);
        u32 seconds=(u32)(ticks/10000000-11644473600ull);
        if (p) wr32(p,seconds);
        return seconds;
    }
    case A_ctime: {
        __time32_t seconds=(__time32_t)rd32(p);
        char text[26];
        if (seconds<0 || _ctime32_s(text,sizeof text,&seconds)) return 0;
        memcpy(w_ptr(0x20000018,26,1),text,26); return 0x20000018;
    }
    default: return w_crt_io(api,a);
    }
}
