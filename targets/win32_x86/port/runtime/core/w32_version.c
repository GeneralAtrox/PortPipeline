/* Only inspect loaded PE resources and the runtime's own system modules. */
#include <windows.h>
#include "w32_loader.h"
#include "w32_history.h"

static u32 options,symbol_process;

void w_state_symbols(Snapshot *s)
{
    SAVE(options); SAVE(symbol_process);
}

/* A bundled DBGHELP takes precedence in the loader. The system fallback
 * knows image bases, but has no host symbol server, process or dump file. */
u32 w_symbols(WApi api,const u32 *a)
{
    switch (api) {
    case A_SymGetOptions: return options;
    case A_SymSetOptions: return options=a[0];
    case A_SymInitialize:
        if (!a[0]) return w_error(6);
        symbol_process=a[0]; return 1;
    case A_MiniDumpWriteDump: return w_error(50);
    default: break;
    }
    if (!symbol_process || symbol_process!=(api==A_StackWalk ? a[1] : a[0])) return w_error(6);
    if (api==A_SymCleanup) { symbol_process=0; return 1; }
    if (api==A_SymGetModuleBase || api==A_SymLoadModule) {
        u32 addr=api==A_SymLoadModule ? a[4] : a[1],i=w_owner(addr);
        return i<32 && w_instance(addr) ? w_modules[i].base : w_error(126);
    }
    return w_error(1168);
}

/* VS_VERSION_INFO lengths are bytes, except text values in UTF-16 units.
 * Children begin on DWORD boundaries. Bound every key and value by its parent. */
typedef struct { u16 size,count,text; wchar_t key[1]; } Block;

static u32 aligned(u32 n) { return (n+3)&~3u; }

static u32 value(const Block *b,u32 available)
{
    if (available<8 || b->size>available || b->text>1) return 0;
    for (u32 i=6;i+2<=b->size;i+=2) {
        if (*(const u16 *)((const u8 *)b+i)) continue;
        u32 off=aligned(i+2);
        return off+b->count*(b->text ? 2u : 1u)<=b->size ? off : 0;
    }
    return 0;
}

static int valid(const Block *b,u32 n)
{
    return b && value(b,n)==40 && !wcscmp(b->key,L"VS_VERSION_INFO") &&
        !b->text && b->count==52 && *(const u32 *)((const u8 *)b+40)==0xfeef04bd;
}

static const Block *child(const Block *b,const wchar_t *key,size_t len)
{
    u32 i=value(b,b->size)+aligned(b->count*(b->text ? 2u : 1u));
    while (i<b->size) {
        const Block *part=(const Block *)((const u8 *)b+i);
        if (!value(part,b->size-i)) return NULL;
        if (wcslen(part->key)==len && !_wcsnicmp(part->key,key,len)) return part;
        i+=aligned(part->size);
    }
    return NULL;
}

static u32 query(const u32 *a,int wide)
{
    if (!a[1] || !a[2] || !a[3] || !w_span(a[0],2,0)) return w_error(87);
    u32 n=rd16(a[0]);
    const Block *root=(const Block *)w_span(a[0],n,0),*b=root;
    if (!valid(root,n)) return w_error(1813);
    wchar_t key[512];
    const wchar_t *path=key;
    if (wide) path=w_utf16(a[1]);
    else if (!MultiByteToWideChar(1252,0,w_str(a[1]),-1,key,512)) return w_error(87);
    if (*path++!='\\') return w_error(1813);
    while (*path) {
        size_t len=wcscspn(path,L"\\");
        b=child(b,path,len);
        if (!b || !len) return w_error(1813);
        path+=len;
        if (*path) ++path;
    }
    u32 count=b->count;
    if (!count) return w_error(1813);
    u32 off=(u32)((const u8 *)b-(const u8 *)root)+value(b,b->size);
    if (b->text) {
        const wchar_t *s=(const wchar_t *)((const u8 *)root+off);
        if (s[count-1]) return w_error(1813);
        if (!wide) {
            /* A parallel buffer keeps prior A and W pointers stable. */
            u8 *tail=w_span(a[0]+n,4+n,0);
            if (!tail || memcmp(tail,"W32A",4)) return w_error(1813);
            off+=n+4;
            char *dst=(char *)w_span(a[0]+off,count,1);
            if (!dst) return w_error(87);
            count=(u32)WideCharToMultiByte(1252,WC_NO_BEST_FIT_CHARS,s,(int)count,dst,(int)count,NULL,NULL);
            if (!count) return w_error(1813);
        }
    } else if (b!=root && (count%4 || _wcsicmp(b->key,L"Translation"))) return w_error(1813);
    wr32(a[2],a[0]+off); wr32(a[3],count);
    return 1;
}

static u32 put(u8 *data,u32 at,const wchar_t *key,const void *src,u32 bytes,int text)
{
    Block *b=(Block *)(data+at);
    u32 size=2*((u32)wcslen(key)+1),off=aligned(6+size);
    memcpy(b->key,key,size);
    b->text=(u16)text;
    b->count=(u16)(text ? bytes/2 : bytes);
    if (bytes) memcpy(data+at+off,src,bytes);
    b->size=(u16)(off+bytes);
    return at+aligned(b->size);
}

/* Virtual DLLs retain their fixed versions. A guest without RT_VERSION
 * gets version zero. Names have already passed w_module's 120 byte cap. */
static u32 fallback(u8 *data,const char *name,int system)
{
    u32 major=system ? 0x50001 : 0,minor=system ? 2600u<<16 : 0;
    if (system && (!_stricmp(name,"d3d9.dll") || !_stricmp(name,"dsound.dll") ||
        !_stricmp(name,"dinput8.dll") || !_stricmp(name,"ddraw.dll"))) {
        major=0x90000; minor=(904u<<16)|6012;
    }
    u32 fixed[]={0xfeef04bd,0x10000,major,minor,major,minor,63,0,0x40004,2,0,0,0};
    u32 var=put(data,0,L"VS_VERSION_INFO",fixed,sizeof fixed,0),translation=0x04b00409;
    u32 at=put(data,var,L"VarFileInfo",NULL,0,1);
    u32 strings=put(data,at,L"Translation",&translation,4,0);
    ((Block *)(data+var))->size=(u16)(strings-var);
    u32 table=put(data,strings,L"StringFileInfo",NULL,0,1);
    at=put(data,table,L"040904B0",NULL,0,1);
    wchar_t version[32],title[128];
    swprintf_s(version,32,L"%u.%u.%u.%u",major>>16,major&65535,minor>>16,minor&65535);
    MultiByteToWideChar(1252,0,name,-1,title,128);
    const wchar_t *keys[]={L"FileVersion",L"ProductVersion",L"FileDescription",L"ProductName"};
    for (u32 i=0;i<4;++i) {
        const wchar_t *s=i<2 ? version : title;
        at=put(data,at,keys[i],s,2*((u32)wcslen(s)+1),1);
    }
    ((Block *)(data+table))->size=(u16)(at-table);
    ((Block *)(data+strings))->size=(u16)(at-strings);
    ((Block *)data)->size=(u16)at;
    return at;
}

u32 w_version(WApi api,const u32 *a)
{
    if (api==A_GetFileVersionInfoExA || api==A_GetFileVersionInfoExW ||
        api==A_GetFileVersionInfoSizeExA || api==A_GetFileVersionInfoSizeExW) {
        if (a[0]&~7u) return w_error(87);
        if (api==A_GetFileVersionInfoExA || api==A_GetFileVersionInfoExW)
            return w_version(api==A_GetFileVersionInfoExW ? A_GetFileVersionInfoW : A_GetFileVersionInfoA,a+1);
        return w_version(api==A_GetFileVersionInfoSizeExW ? A_GetFileVersionInfoSizeW : A_GetFileVersionInfoSizeA,a+1);
    }
    if (!a[0]) return w_error(87);
    if (api==A_VerQueryValueA || api==A_VerQueryValueW) return query(a,api==A_VerQueryValueW);
    int size=api==A_GetFileVersionInfoSizeA || api==A_GetFileVersionInfoSizeW;
    if (size && a[1]) wr32(a[1],0);
    u32 path=api==A_GetFileVersionInfoSizeW || api==A_GetFileVersionInfoW ? w_narrow(a[0]) : a[0];
    if (!path) return w_error(87);
    const char *name=strrchr(w_str(path),'\\');
    name=w_basename(name ? name+1 : w_str(path));
    u32 module=w_module(name);
    if (!module) return w_error(1813);
    u8 profile[2048]={0};
    const u8 *src=profile;
    u32 n=0;
    if (module>A_count) {
        u32 args[]={module,1,16};
        args[1]=w_resource(A_FindResourceA,args);
        if (args[1]) {
            u32 avail=w_resource(A_SizeofResource,args),p=w_resource(A_LoadResource,args);
            src=w_span(p,avail,0);
            if (!valid((const Block *)src,avail)) return w_error(1813);
            n=rd16(p);
        }
    }
    if (!n) n=fallback(profile,name,module<=A_count);
    u32 bytes=2*n+4;
    if (size) return bytes;
    if (a[2]<bytes || !a[3]) return w_error(122);
    u8 *dst=w_ptr(a[3],bytes,1);
    memmove(dst,src,n);
    memcpy(dst+n,"W32A",4);
    memset(dst+n+4,0,n);
    return 1;
}
