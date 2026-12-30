/* Load only the pinned x64 SDK helper. Guest code, descriptors and DLL
 * names are never passed to the host loader. All visible buffers are PE32. */
#include "dxmath.h"
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>

static HMODULE sdk;
typedef struct Known { const char *name; FARPROC fn; } Known;
static Known symbols[512];

int x_symbol(const char *name,void *out)
{
    /* Games call the maths thousands of times a frame. Names are literals. */
    Known *known=&symbols[((size_t)name>>3)%512];
    if (known->name==name) { memcpy(out,&known->fn,sizeof known->fn); return 1; }
    if (!sdk) sdk=LoadLibraryExW(L"d3dx9_25.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    FARPROC fn=sdk ? GetProcAddress(sdk,name) : NULL;
    if (fn) *known=(Known){name,fn};
    if (!fn) fprintf(stderr,"missing system D3DX9_25 export %s\n",name);
    memcpy(out,&fn,sizeof fn);
    return fn!=NULL;
}

static u32 buffer(WObject *o,u32 slot,const u32 *a)
{
    if (!slot) return w_query(o,a,0);
    return slot==3 ? o->data : o->bytes;
}

static void drop(WObject *o) { w_heap(A_GlobalFree,&o->data); }
static void close_sdk(void) { x_cleanup(); if (sdk) FreeLibrary(sdk); sdk=NULL; memset(symbols,0,sizeof symbols); }

static const WClass classes[]={
    {X_BUFFER,buffer,drop,{3,1,1,1,1}},
    {X_POOL,x_fx_method,x_end,{3,1,1}},
    {X_LINK,x_fx_method,x_end,{3,1,1,2,1,2,2,3,2,2,3,7,7,7,1}},
    {X_CTAB,x_fx_method,x_end,{
        3,1,1,1,1,2,4,2,3,3,3,2,5,4,5,4,5,4,5,4,5,4,5,5,4,5,5}},
    {X_EFFECT,x_fx_method,x_end,{
        3,1,1,2,3,3,3,3,3,3,3,3,2,2,3,3,2,2,3,3,
        4,4,3,3,4,4,3,3,4,4,3,3,4,4,3,3,4,4,3,3,
        4,4,4,4,3,3,4,4,4,4,3,3,3,3,3,3,4,2,2,1,
        2,3,3,3,2,1,1,1,2,1,1,2,2,1,1,2,3}},
    {X_MESH,x_method,x_object_drop,{3,1,1,2,1,1,1,2,1,1,2,5,5,2,2,3,1,3,1,3,3,3,2,3,1,6,5,2}},
    {X_SPRITE,x_method,x_object_drop,{3,1,1,2,2,2,3,3,2,6,1,1,1,1}},
    {X_FONT,x_method,x_object_drop,{3,1,1,2,2,2,2,2,1,5,3,3,3,3,7,7,1,1}},
    {0}
};
const WPack w_pack_d3dx9={.classes=classes,.state=x_state,.close=close_sdk};

u32 x_buffer(u32 out,u32 size,const void *data)
{
    if (!out || !size) return (u32)E_INVALIDARG;
    u32 alloc[]={64,size},p=w_heap(A_GlobalAlloc,alloc);
    if (!p) return (u32)E_OUTOFMEMORY;
    WObject *o=w_create(X_BUFFER,out);
    o->bytes=size; o->data=p;
    if (data) memcpy(w_ptr(p,size,1),data,size);
    return 0;
}

static u32 file_path(u32 path,int wide)
{
    if (!wide) return path;
    char str[260];
    for (u32 i=0;i<260;++i) {
        u32 c=rd16(path+i*2);
        if (c>255) return 0;
        str[i]=(char)c;
        if (!c) return w_string(str);
    }
    return 0;
}

static u32 open_guest(u32 path,int wide,int write)
{
    u32 args[]={file_path(path,wide),write ? GENERIC_WRITE : GENERIC_READ,1,0,write ? 2u : 3u,0,0};
    return args[0] ? w_journal(A_CreateFileA,args,w_file) : UINT32_MAX;
}

u32 x_read(u32 path,int wide,u32 *size)
{
    u32 handle=open_guest(path,wide,0);
    if (handle==UINT32_MAX) return 0;
    u32 seek[]={handle,0,0,2};
    u32 n=w_journal(A_SetFilePointer,seek,w_file);
    seek[3]=0;
    u32 alloc[]={0,n},p=0;
    if (n && n<=0x4000000 && !w_journal(A_SetFilePointer,seek,w_file)) {
        p=w_heap(A_GlobalAlloc,alloc);
        u32 args[]={handle,p,n,w_thread->cpu.esp-16,0};
        if (p && (!w_journal(A_ReadFile,args,w_file) || rd32(args[3])!=n)) {
            w_heap(A_GlobalFree,&p); p=0;
        }
    }
    w_close(handle); *size=n; return p;
}

u32 x_write(u32 path,int wide,u32 data,u32 size)
{
    u32 handle=open_guest(path,wide,1);
    if (handle==UINT32_MAX) return (u32)E_FAIL;
    u32 args[]={handle,data,size,w_thread->cpu.esp-16,0};
    int ok=w_journal(A_WriteFile,args,w_file) && rd32(args[3])==size;
    w_close(handle);
    return ok ? 0 : (u32)E_FAIL;
}

static u32 publish(ID3DBlob *b,u32 out)
{
    if (!b) return 0;
    u32 hr=out ? x_buffer(out,(u32)b->lpVtbl->GetBufferSize(b),b->lpVtbl->GetBufferPointer(b)) : 0;
    b->lpVtbl->Release(b);
    return hr;
}

static u32 shader(const u32 *a,int assemble)
{
    typedef HRESULT (*Assemble)(const void *,u32,const D3D_SHADER_MACRO *,void *,u32,ID3DBlob **,ID3DBlob **);
    typedef HRESULT (*Compile)(const void *,u32,const D3D_SHADER_MACRO *,void *,const char *,const char *,
                               u32,ID3DBlob **,ID3DBlob **,void *);
    u32 output=a[assemble ? 5 : 7],errors=a[assemble ? 6 : 8];
    if (!output || !a[0] || !a[1]) return (u32)E_INVALIDARG;
    wr32(output,0);
    if (errors) wr32(errors,0);
    if (!assemble && a[9]) wr32(a[9],0);
    if (a[3]) return (u32)E_NOTIMPL;
    D3D_SHADER_MACRO macros[65]={0};
    for (u32 p=a[2],i=0;p && rd32(p);p+=8,++i) {
        if (i==64) return (u32)E_INVALIDARG;
        macros[i].Name=w_str(rd32(p));
        macros[i].Definition=rd32(p+4) ? w_str(rd32(p+4)) : "";
    }
    const void *src=w_ptr(a[0],a[1],0);
    ID3DBlob *code=NULL,*log=NULL;
    void *table=NULL;
    HRESULT hr;
    if (assemble) {
        Assemble fn;
        if (!x_symbol("D3DXAssembleShader",&fn)) return (u32)E_NOTIMPL;
        hr=fn(src,a[1],macros,NULL,a[4],&code,&log);
    } else {
        Compile fn;
        if (!x_symbol("D3DXCompileShader",&fn)) return (u32)E_NOTIMPL;
        hr=fn(src,a[1],macros,NULL,w_str(a[4]),w_str(a[5]),a[6],&code,&log,a[9] ? &table : NULL);
    }
    publish(log,errors);
    u32 result=publish(code,output);
    if (table) {
        u32 status=x_table(table,FAILED(hr) || result ? 0 : a[9]);
        if (!result && status) {
            if (rd32(output)) w_release(w_object(rd32(output),X_BUFFER));
            wr32(output,0); result=status;
        }
    }
    return FAILED(hr) ? (u32)hr : result;
}

u32 w_x_legacy(WApi api,const u32 *a)
{
    switch (api) {
    case A_D3DXGetVertexShaderProfile: return w_string("vs_2_0");
    case A_D3DXGetPixelShaderProfile: return w_string("ps_2_0");
    case A_D3DXGetShaderVersion: return a[0] ? rd32(a[0]) : 0;
    case A_D3DXCreateEffectPool: case A_D3DXCreateEffect: case A_D3DXCreateFragmentLinker: return x_effect(api,a);
    case A_D3DXCreateFontA: case A_D3DXCreateSprite: case A_D3DXCreateSphere: return x_create(api,a);
    case A_D3DXCreateBuffer: return x_buffer(a[1],a[0],NULL);
    case A_D3DXAssembleShader: return shader(a,1);
    case A_D3DXCompileShader: return shader(a,0);
    case A_D3DXCompileShaderFromFileA: {
        u32 args[10]={0};
        args[0]=x_read(a[0],0,args+1);
        if (!args[0]) return 0x88760b59;
        memcpy(args+2,a+1,32);
        u32 hr=shader(args,0);
        w_heap(A_GlobalFree,args);
        return hr;
    }
    default: fprintf(stderr,"unsupported D3DX object %u pc=%08x\n",api,w_thread->site); return (u32)E_NOTIMPL;
    }
}
