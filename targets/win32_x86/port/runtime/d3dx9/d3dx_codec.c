/* Stack-local SDK surface backed by the selected validated CPU level.
 * No native D3D9 device or window is created. */
#include "d3d9/dx9.h"
#include "dxmath.h"
#include <d3d9.h>
#include <d3dcompiler.h>

typedef struct {
    IDirect3DSurface9 iface;
    D3DSURFACE_DESC desc;
    u8 *bits;
    u32 pitch;
} Surface;
typedef struct { u32 w,h,d,levels,format,type,file; } Info;
u32 x_filter(WObject *o,u32 first,u32 filter);

static HRESULT WINAPI description(IDirect3DSurface9 *self,D3DSURFACE_DESC *out)
{
    *out=((Surface *)self)->desc; return S_OK;
}

static HRESULT WINAPI lock_rect(IDirect3DSurface9 *self,D3DLOCKED_RECT *out,const RECT *r,DWORD flags)
{
    (void)flags;
    Surface *s=(Surface *)self;
    out->Pitch=(int)s->pitch; out->pBits=s->bits;
    if (r) {
        if (r->left<0 || r->top<0 || r->left>=r->right || r->top>=r->bottom ||
            (u32)r->right>s->desc.Width || (u32)r->bottom>s->desc.Height) return E_INVALIDARG;
        out->pBits=s->bits+r->top*s->pitch+r->left*(s->pitch/s->desc.Width);
    }
    return S_OK;
}

static HRESULT WINAPI unlock_rect(IDirect3DSurface9 *self) { (void)self; return S_OK; }
static ULONG WINAPI ref(IDirect3DSurface9 *self) { (void)self; return 1; }
static HRESULT WINAPI no_device(IDirect3DSurface9 *self,IDirect3DDevice9 **out)
{
    (void)self; *out=NULL; return E_NOINTERFACE;
}

static int surface(Surface *s,WObject *o)
{
    static IDirect3DSurface9Vtbl methods={
        .GetDesc=description,.LockRect=lock_rect,.UnlockRect=unlock_rect,
        .AddRef=ref,.Release=ref,.GetDevice=no_device};
    Image9 i=o->d3d9;
    if (((i.format<21 || i.format>26) && i.format!=50 && i.format!=51) || !i.w || !i.h || o->locked || !n_sync(o,0)) return 0;
    *s=(Surface){{&methods},{(D3DFORMAT)i.format,D3DRTYPE_SURFACE,0,D3DPOOL_SYSTEMMEM,
        D3DMULTISAMPLE_NONE,0,i.w,i.h},w_ptr(o->data,i.pitch*i.h,1),i.pitch};
    return 1;
}

static u32 decode(WObject *o,u32 rect,u32 data,u32 size,u32 src,u32 filter,u32 key,u32 info)
{
    typedef HRESULT (*Load)(IDirect3DSurface9 *,void *,void *,const void *,u32,void *,u32,u32,Info *);
    Load fn;
    Surface dst;
    if (!size || !surface(&dst,o) || !x_symbol("D3DXLoadSurfaceFromFileInMemory",&fn)) return BAD;
    Info meta;
    HRESULT hr=fn(&dst.iface,NULL,rect ? w_ptr(rect,16,0) : NULL,w_ptr(data,size,0),size,
        src ? w_ptr(src,16,0) : NULL,filter,key,&meta);
    if (SUCCEEDED(hr)) {
        if (info) memcpy(w_ptr(info,sizeof meta,1),&meta,sizeof meta);
        n_discard(o); ++(o->d3d9.parent ? n_obj(o->d3d9.parent) : o)->d3d9.generation;
    }
    return (u32)hr;
}

static u32 save(WApi api,const u32 *a)
{
    typedef HRESULT (*Save)(ID3DBlob **,u32,IDirect3DSurface9 *,const void *,void *);
    Save fn;
    Surface src;
    int memory=api==A_D3DXSaveTextureToFileInMemory;
    int texture=memory || api==A_D3DXSaveTextureToFileA;
    WObject *o=w_object(a[2],texture ? N_TEX : N_SURF);
    if (!surface(&src,o) || !x_symbol("D3DXSaveSurfaceToFileInMemory",&fn)) return BAD;
    ID3DBlob *blob=NULL;
    HRESULT hr=fn(&blob,a[1],&src.iface,NULL,!texture && a[4] ? w_ptr(a[4],16,0) : NULL);
    if (FAILED(hr) || !blob) return (u32)hr;
    u32 n=(u32)blob->lpVtbl->GetBufferSize(blob);
    const void *bytes=blob->lpVtbl->GetBufferPointer(blob);
    u32 out=memory ? a[0] : w_thread->cpu.esp-20;
    u32 result=x_buffer(out,n,bytes);
    blob->lpVtbl->Release(blob);
    if (!result && !memory) {
        WObject *b=w_object(rd32(out),64);
        result=x_write(a[0],api==A_D3DXSaveSurfaceToFileW,b->data,b->bytes);
        w_release(b);
    }
    return result;
}

u32 x_dds(const u32 *a,u32 type);

static u32 from_memory(WApi api,const u32 *a)
{
    typedef HRESULT (*ReadInfo)(const void *,u32,Info *);
    ReadInfo read_info;
    int query=api==A_D3DXGetImageInfoFromFileInMemory;
    u32 data=a[!query],size=a[!query+1];
    if (!size || !w_span(data,size,0) || (!query && (!nine.device || a[0]!=nine.device))) return BAD;
    if (!query && size>=128 && rd32(data)==0x20534444 && api==A_D3DXCreateTextureFromFileInMemoryEx)
        return x_dds(a,N_TEX);
    if (!size || !x_symbol("D3DXGetImageInfoFromFileInMemory",&read_info)) return BAD;
    Info info;
    HRESULT hr=read_info(w_ptr(data,size,0),size,&info);
    if (FAILED(hr)) return (u32)hr;
    if (query) { memcpy(w_ptr(a[2],sizeof info,1),&info,sizeof info); return 0; }
    int simple=api==A_D3DXCreateTextureFromFileInMemory;
    u32 w=simple || a[3]>=0xfffffffdu ? info.w : a[3];
    u32 h=simple || a[4]>=0xfffffffdu ? info.h : a[4];
    u32 levels=simple || a[5]>=0xfffffffdu ? 0 : a[5];
    u32 fmt=simple || !a[7] || a[7]>=0xfffffffdu ? 21 : a[7];
    u32 out=a[simple ? 3 : 14];
    u32 result=n_image(N_TEX,w,h,1,levels,simple ? 0 : a[6],fmt,simple ? 1 : a[8],out);
    if (result) return result;
    WObject *o=n_obj(rd32(out));
    result=decode(o,0,data,size,0,simple ? UINT32_MAX : a[9],simple ? 0 : a[11],simple ? 0 : a[12]);
    if (!result) result=x_filter(o,0,simple ? UINT32_MAX : a[10]);
    if (result) { w_release(o); wr32(out,0); }
    return result;
}

u32 x_codec(WApi api,const u32 *a)
{
    switch (api) {
    case A_D3DXCreateCubeTextureFromFileInMemoryEx: return x_dds(a,N_CUBE);
    case A_D3DXCreateVolumeTextureFromFileInMemoryEx: return x_dds(a,N_VTEX);
    case A_D3DXLoadSurfaceFromFileInMemory:
        return decode(w_object(a[0],N_SURF),a[2],a[3],a[4],a[5],a[6],a[7],a[8]);
    case A_D3DXLoadSurfaceFromFileW: {
        u32 size,p=x_read(a[3],1,&size);
        if (!p) return 0x88760b59;
        u32 result=decode(w_object(a[0],N_SURF),a[2],p,size,a[4],a[5],a[6],a[7]);
        w_heap(A_GlobalFree,&p); return result;
    }
    case A_D3DXSaveTextureToFileA: case A_D3DXSaveTextureToFileInMemory:
    case A_D3DXSaveSurfaceToFileA: case A_D3DXSaveSurfaceToFileW: return save(api,a);
    case A_D3DXGetImageInfoFromFileInMemory:
    case A_D3DXCreateTextureFromFileInMemory:
    case A_D3DXCreateTextureFromFileInMemoryEx: return from_memory(api,a);
    case A_D3DXCreateTextureFromFileA: case A_D3DXCreateTextureFromFileExW: {
        int wide=api==A_D3DXCreateTextureFromFileExW;
        u32 args[15]={a[0]};
        args[1]=x_read(a[1],wide,args+2);
        if (!args[1]) return 0x88760b59;
        memcpy(args+3,a+2,wide ? 48 : 4);
        u32 result=from_memory(wide ? A_D3DXCreateTextureFromFileInMemoryEx : A_D3DXCreateTextureFromFileInMemory,args);
        w_heap(A_GlobalFree,args+1);
        return result;
    }
    default: return UNSUP;
    }
}
