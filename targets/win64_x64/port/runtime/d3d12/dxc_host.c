/* dxcapi.h exposes C++ interfaces. Use only the documented Win64 prefix
   of each host vtable. No host object outlives a single Compile call. */
#include "dxc_guest.h"
#include <shlobj.h>

typedef HRESULT (WINAPI *CreateDxc)(REFCLSID,REFIID,void **);
typedef struct HostResult HostResult;
typedef struct HostCompiler HostCompiler;
typedef struct CompilerMethods {
    IUnknownVtbl base;
    HRESULT (WINAPI *compile)(HostCompiler *,const void *,LPCWSTR *,UINT,void *,REFIID,HostResult **);
} CompilerMethods;
typedef struct ResultMethods {
    IUnknownVtbl base;
    HRESULT (WINAPI *status)(HostResult *,HRESULT *);
    HRESULT (WINAPI *result)(HostResult *,ID3D10Blob **);
    HRESULT (WINAPI *errors)(HostResult *,ID3D10Blob **);
    BOOL (WINAPI *has)(HostResult *,UINT);
    HRESULT (WINAPI *output)(HostResult *,UINT,REFIID,ID3D10Blob **,void **);
} ResultMethods;
struct HostCompiler {const CompilerMethods *v;};
struct HostResult {const ResultMethods *v;};

/* The override can only select an installed candidate. Never accept a
   relative filename, a game copy, a redirected directory or PATH lookup. */
static HMODULE candidate(const wchar_t *path,const wchar_t *override)
{
    if(*override && _wcsicmp(path,override)) return NULL;
    HANDLE h=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,0,NULL);
    if(h==INVALID_HANDLE_VALUE) return NULL;
    wchar_t actual[MAX_PATH+4];
    DWORD n=GetFinalPathNameByHandleW(h,actual,ARRAYSIZE(actual),0);
    HMODULE lib=NULL;
    if(n>4 && n<ARRAYSIZE(actual) && !_wcsicmp(actual+4,path))
        lib=LoadLibraryExW(path,NULL,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
    CloseHandle(h);
    return lib;
}
static HMODULE sdk(void)
{
    wchar_t override[MAX_PATH]={0},root[MAX_PATH],path[MAX_PATH],pattern[MAX_PATH];
    if(GetEnvironmentVariableW(L"DXC_HOST_DLL",override,MAX_PATH)>=MAX_PATH) return NULL;
    if(SUCCEEDED(SHGetFolderPathW(NULL,CSIDL_PROGRAM_FILESX86,NULL,0,root)) &&
       swprintf_s(pattern,MAX_PATH,L"%ls\\Windows Kits\\10\\bin\\10.*",root)>0){
        WIN32_FIND_DATAW item;
        HANDLE find=FindFirstFileW(pattern,&item);
        if(find!=INVALID_HANDLE_VALUE){
            HMODULE best=NULL;
            wchar_t version[64]={0};
            do{
                wchar_t *v=item.cFileName;
                if(!(item.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) || wcsspn(v,L"0123456789.")!=wcslen(v) ||
                   wcslen(v)>=ARRAYSIZE(version) || wcscmp(v,version)<=0) continue;
                if(swprintf_s(path,MAX_PATH,L"%ls\\Windows Kits\\10\\bin\\%ls\\x64\\dxcompiler.dll",root,v)<0)
                    continue;
                HMODULE lib=candidate(path,override);
                if(lib){
                    if(best) FreeLibrary(best);
                    best=lib;wcscpy(version,v);
                }
            }while(FindNextFileW(find,&item));
            FindClose(find);
            if(best) return best;
        }
    }
    UINT len=GetSystemDirectoryW(root,MAX_PATH);
    if(!len || len>=MAX_PATH || swprintf_s(path,MAX_PATH,L"%ls\\dxcompiler.dll",root)<0) return NULL;
    return candidate(path,override);
}

/* Permit shader options, never plugin loaders, response files, host
   include paths, or commands with file output. The source is in memory. */
static int allowed(LPCWSTR *args,UINT count)
{
    static const wchar_t *const simple[]={
        L"O0",L"O1",L"O2",L"O3",L"Od",L"WX",L"Zpc",L"Zpr",L"Ges",L"Gis",L"Gec",
        L"no-warnings",L"enable-16bit-types",L"flegacy-resource-reservation",
        L"Qstrip_reflect",L"Qstrip_debug",L"Qstrip_rootsignature",L"all_resources_bound"
    };
    for(UINT i=0;i<count;i++){
        LPCWSTR s=args[i];
        if(*s!=L'-' && *s!=L'/'){
            if(i==0 && !wcspbrk(s,L"@:/\\")) continue;
            return 0;
        }
        ++s;
        if(!wcscmp(s,L"HV") || !wcscmp(s,L"E") || !wcscmp(s,L"T") || !wcscmp(s,L"D")){
            if(++i==count || !*args[i] || wcschr(L"-/@",*args[i])) return 0;
            continue;
        }
        if((*s=='D' || *s=='T' || *s=='E') && s[1]) continue;
        UINT j=0;
        while(j<ARRAYSIZE(simple) && wcscmp(s,simple[j])) j++;
        if(j==ARRAYSIZE(simple)) return 0;
    }
    return 1;
}
u32 dxc_compile(Machine *m,u64 out)
{
    if(A(4)) return UNSUPPORTED;
    const DxcSource *src=IN12(DxcSource,A(1));
    UINT n=U(3);
    if(!src || !src->address || src->size>INT_MAX || n>1024 || (n && !A(2))) return ARG;
    struct {const void *ptr;SIZE_T bytes;UINT cp;} input={R(src->address,src->size),src->size,src->encoding};
    LPCWSTR args[1024];
    for(UINT i=0;i<n;i++){
        u64 p=GET(A(2)+8*i,8);
        if(!p) return ARG;
        args[i]=w_wide(m,p);
    }
    if(!allowed(args,n)) return UNSUPPORTED;
    HMODULE lib=sdk();
    if(!lib) return UNSUPPORTED;
    FARPROC proc=GetProcAddress(lib,"DxcCreateInstance");
    CreateDxc create;
    memcpy(&create,&proc,sizeof create);
    HostCompiler *compiler=NULL;
    HostResult *result=NULL;
    ID3D10Blob *parts[9]={0};
    HRESULT hr=create?create(&compiler_class,&compiler_id,(void **)&compiler):E_NOTIMPL;
    if(SUCCEEDED(hr)) hr=compiler->v->compile(compiler,&input,args,n,NULL,&result_id,&result);
    HRESULT status=E_FAIL;
    if(SUCCEEDED(hr)) hr=result->v->status(result,&status);
    if(SUCCEEDED(hr)){
        const UINT kinds[]={1,2,4,8};
        for(UINT i=0;i<ARRAYSIZE(kinds);i++){
            UINT k=kinds[i];
            if((k==2 || SUCCEEDED(status)) && result->v->has(result,k)){
                hr=result->v->output(result,k,&IID_ID3D10Blob,&parts[k],NULL);
                if(FAILED(hr)) break;
            }
        }
    }
    u32 code=FAILED(hr)?HR(hr):dxc_result(m,out,HR(status),parts);
    for(UINT i=0;i<ARRAYSIZE(parts);i++) DROP(parts[i]);
    DROP(result);DROP(compiler);FreeLibrary(lib);
    return code;
}
