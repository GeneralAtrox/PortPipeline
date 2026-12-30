/* Only lexical shlwapi operations may see host pointers. All file queries
 * go through the same virtual drive and overlay as GetFileAttributes. */
#include "w32_files.h"
#include <shlwapi.h>
#pragma comment(lib,"shlwapi.lib")

static u32 path_query(WApi api,u32 p)
{
    int wide=api==A_PathFileExistsW || api==A_PathIsDirectoryW;
    u32 attr=w_extended(wide ? A_GetFileAttributesW : A_GetFileAttributesA,(u32[]){p,0,0});
    if (attr==INVALID_FILE_ATTRIBUTES) return 0;
    return api==A_PathIsDirectoryA || api==A_PathIsDirectoryW ? attr&FILE_ATTRIBUTE_DIRECTORY : 1;
}

/* Work in local MAX_PATH buffers. Never expose a guest pointer to a
 * mutating host routine or mark an entire page dirty for a short result. */
#define LEXICAL(S,T,STR,LEN) \
static u32 lexical_##S(WApi api,u32 p,u32 q) \
{ \
    T text[MAX_PATH]={0}; \
    const T *s=p ? STR(p) : NULL; \
    const T *arg=q ? STR(q) : NULL; \
    u32 ok=1; \
    if (!s || LEN(s)>=MAX_PATH || (arg && LEN(arg)>=MAX_PATH)) return 0; \
    memcpy(text,s,(LEN(s)+1)*sizeof(T)); \
    switch (api) { \
    case A_PathRemoveFileSpec##S: ok=(u32)PathRemoveFileSpec##S(text); break; \
    case A_PathStripToRoot##S: ok=(u32)PathStripToRoot##S(text); break; \
    case A_PathRemoveExtension##S: PathRemoveExtension##S(text); break; \
    case A_PathStripPath##S: PathStripPath##S(text); break; \
    case A_PathUnquoteSpaces##S: PathUnquoteSpaces##S(text); break; \
    case A_PathIsUNC##S: return (u32)PathIsUNC##S(text); \
    case A_PathIsRelative##S: return (u32)PathIsRelative##S(text); \
    case A_PathIsRoot##S: return (u32)PathIsRoot##S(text); \
    case A_PathGetDriveNumber##S: return (u32)PathGetDriveNumber##S(text); \
    case A_PathMatchSpec##S: return arg && PathMatchSpec##S(text,arg); \
    case A_PathAppend##S: if (!arg || !PathAppend##S(text,arg)) return 0; break; \
    case A_PathAddBackslash##S: \
        if (LEN(text)>=MAX_PATH-1 || !PathAddBackslash##S(text)) return 0; \
        ok=p+(u32)(LEN(text)*sizeof(T)); break; \
    case A_PathRemoveBackslash##S: \
        ok=p+(u32)((PathRemoveBackslash##S(text)-text)*sizeof(T)); break; \
    default: return w_error(87); \
    } \
    u32 bytes=(u32)((LEN(text)+1)*sizeof(T)); \
    memcpy(w_ptr(p,bytes,1),text,bytes); return ok; \
}

LEXICAL(A,char,w_str,strlen)
LEXICAL(W,wchar_t,w_utf16,wcslen)

u32 w_shell_path(WApi api,const u32 *a)
{
    u32 p=a[0],q=a[1],r=a[2];
    if (!p) return 0;
    switch (api) {
    case A_PathFileExistsA: case A_PathFileExistsW:
    case A_PathIsDirectoryA: case A_PathIsDirectoryW: return path_query(api,p);
    case A_PathFindExtensionW: case A_PathFindFileNameW: {
        const WCHAR *s=w_utf16(p);
        const WCHAR *where=api==A_PathFindExtensionW ? PathFindExtensionW(s) : PathFindFileNameW(s);
        return p+2*(u32)(where-s);
    }
    case A_StrStrIA: case A_StrStrA: {
        const char *s=w_str(p),*sub=w_str(q);
        const char *at=api==A_StrStrIA ? StrStrIA(s,sub) : strstr(s,sub);
        return at ? p+(u32)(at-s) : 0;
    }
    case A_StrStrIW: case A_StrStrW: {
        const WCHAR *s=w_utf16(p),*sub=w_utf16(q);
        const WCHAR *at=api==A_StrStrIW ? StrStrIW(s,sub) : wcsstr(s,sub);
        return at ? p+2*(u32)(at-s) : 0;
    }
    case A_PathCanonicalizeA: case A_PathCombineA: {
        char out[MAX_PATH]={0};
        const char *dir=q ? w_str(q) : NULL,*file=r ? w_str(r) : NULL;
        if ((dir && strlen(dir)>=MAX_PATH) || (file && strlen(file)>=MAX_PATH)) return 0;
        if (api==A_PathCombineA ? !PathCombineA(out,dir,file) : !dir || !PathCanonicalizeA(out,dir)) return 0;
        u32 n=(u32)strlen(out)+1;
        memcpy(w_ptr(p,n,1),out,n); return api==A_PathCombineA ? p : 1;
    }
    case A_PathCanonicalizeW: case A_PathCombineW: {
        WCHAR out[MAX_PATH]={0};
        const WCHAR *dir=q ? w_utf16(q) : NULL,*file=r ? w_utf16(r) : NULL;
        if ((dir && wcslen(dir)>=MAX_PATH) || (file && wcslen(file)>=MAX_PATH)) return 0;
        if (api==A_PathCombineW ? !PathCombineW(out,dir,file) : !dir || !PathCanonicalizeW(out,dir)) return 0;
        u32 n=2*(u32)wcslen(out)+2;
        memcpy(w_ptr(p,n,1),out,n); return api==A_PathCombineW ? p : 1;
    }
    default:
        /* Adjacent A,W pairs in ecosystem.inc. */
        if (api!=A_PathMatchSpecW && api!=A_PathMatchSpecA && api!=A_PathAppendA && api!=A_PathAppendW) q=0;
        return (api-A_PathRemoveFileSpecA)%2 ? lexical_W(api,p,q) : lexical_A(api,p,q);
    }
}
