/* The legacy SDK requests an IDirect3DDevice9 while compiling effects.
 * Route pass state to the normal guest device. No native D3D9 renderer. */
#include "d3d9/dx9.h"
#include <d3d9.h>
#include "dxmath.h"

typedef IDirect3DDevice9 Device;
typedef struct { const void *table; ULONG refs; u32 va; } Shader;

/* A method the SDK was never seen to call answers instead of jumping to 0. */
static HRESULT WINAPI unknown(void);
static void complete(void *table,size_t bytes)
{
    HRESULT (WINAPI *fallback)(void)=unknown;
    for (size_t i=0;i<bytes;i+=sizeof fallback) {
        void *p;
        memcpy(&p,(u8 *)table+i,sizeof p);
        if (!p) memcpy((u8 *)table+i,&fallback,sizeof fallback);
    }
}

static ULONG WINAPI retain(Device *d) { (void)d; return 2; }
static ULONG WINAPI release(Device *d) { (void)d; return 1; }
static HRESULT WINAPI unknown(void) { fprintf(stderr,"unsupported SDK device method\n"); return E_NOTIMPL; }

static HRESULT WINAPI caps(Device *d,D3DCAPS9 *out)
{
    (void)d;
    u32 alloc[]={0,sizeof *out},p=w_heap(A_GlobalAlloc,alloc);
    if (!p) return E_OUTOFMEMORY;
    n_caps(p); memcpy(out,w_ptr(p,sizeof *out,0),sizeof *out);
    w_heap(A_GlobalFree,&p);
    return S_OK;
}

static HRESULT WINAPI creation(Device *d,D3DDEVICE_CREATION_PARAMETERS *params)
{
    (void)d;
    *params=(D3DDEVICE_CREATION_PARAMETERS){0,D3DDEVTYPE_HAL,NULL,D3DCREATE_HARDWARE_VERTEXPROCESSING};
    return S_OK;
}

static ULONG WINAPI add(Shader *s) { return ++s->refs; }
static ULONG WINAPI drop(Shader *s)
{
    if (--s->refs) return s->refs;
    if (!x_detaching) w_release(n_obj(s->va));
    free(s); return 0;
}

static HRESULT WINAPI query(Shader *s,REFIID iid,void **out)
{
    (void)s; (void)iid; *out=NULL; return E_NOINTERFACE;
}

static HRESULT WINAPI function(Shader *s,void *data,UINT *size)
{
    WObject *o=n_obj(s->va);
    if (data && *size<o->bytes) return E_INVALIDARG;
    if (data) memcpy(data,w_ptr(o->data,o->bytes,0),o->bytes);
    *size=o->bytes;
    return S_OK;
}

static HRESULT WINAPI device(Shader *s,Device **out);
static const struct {
    HRESULT (WINAPI *qi)(Shader *,REFIID,void **);
    ULONG (WINAPI *ref)(Shader *), (WINAPI *rel)(Shader *);
    HRESULT (WINAPI *dev)(Shader *,Device **);
    HRESULT (WINAPI *get)(Shader *,void *,UINT *);
} shader_table={query,add,drop,device,function};

static HRESULT create(const DWORD *tokens,u32 type,void *out)
{
    typedef UINT (WINAPI *Size)(const DWORD *);
    Size size;
    if (!x_symbol("D3DXGetShaderSize",&size)) return E_NOTIMPL;
    u32 bytes=size(tokens);
    if (!bytes || bytes>65536) return E_INVALIDARG;
    Shader *s=calloc(1,sizeof *s);
    if (!s) return E_OUTOFMEMORY;
    u32 args[]={64,65540},p=w_heap(A_GlobalAlloc,args);
    if (!p) { free(s); return E_OUTOFMEMORY; }
    memcpy(w_ptr(p,bytes,1),tokens,bytes);
    HRESULT hr=(HRESULT)n_shader(type,p,p+65536);
    if (SUCCEEDED(hr)) {
        s->va=rd32(p+65536); s->table=&shader_table; s->refs=1;
        memcpy(out,&s,sizeof s);
    } else free(s);
    w_heap(A_GlobalFree,&p); return hr;
}

#define STAGE(name,T,kind,field,index) \
static HRESULT WINAPI make_##name(Device *d,const DWORD *code,T **out) \
{ (void)d; return create(code,kind,out); } \
static HRESULT WINAPI set_##name(Device *d,T *shader) \
{ \
    (void)d; Shader *s=(Shader *)shader; \
    if (s && s->table!=&shader_table) return E_INVALIDARG; \
    n_set(&nine.field,s ? s->va : 0); return S_OK; \
} \
static HRESULT WINAPI name##_floats(Device *d,UINT k,const float *p,UINT n) \
{ \
    (void)d; u32 limit=index ? 32 : 256; if (k>=limit || n>limit-k) return E_INVALIDARG; \
    memcpy(nine.regs[index].c[k],p,n*16); return S_OK; \
} \
static HRESULT WINAPI name##_ints(Device *d,UINT k,const int *p,UINT n) \
{ \
    (void)d; if (k>=16 || n>16-k) return E_INVALIDARG; \
    memcpy(nine.regs[index].i[k],p,n*16); return S_OK; \
} \
static HRESULT WINAPI name##_bools(Device *d,UINT k,const BOOL *p,UINT n) \
{ \
    (void)d; if (k>=16 || n>16-k) return E_INVALIDARG; \
    for (UINT j=0;j<n;++j) nine.regs[index].b[k+j][0]=!!p[j]; \
    return S_OK; \
}
STAGE(vs,IDirect3DVertexShader9,N_VS,vs,0)
STAGE(ps,IDirect3DPixelShader9,N_PS,ps,1)

static HRESULT WINAPI transform(Device *d,D3DTRANSFORMSTATETYPE state,const D3DMATRIX *value)
{
    (void)d;
    float *target=n_transform((u32)state);
    if (!target || !value) return E_INVALIDARG;
    n_store(target,value,sizeof *value);
    return S_OK;
}

static HRESULT WINAPI render(Device *d,D3DRENDERSTATETYPE k,DWORD v)
{
    (void)d; if ((u32)k>=256) return E_INVALIDARG;
    nine.ff.rs[k]=v; return S_OK;
}

static HRESULT WINAPI sampler(Device *d,DWORD i,D3DSAMPLERSTATETYPE k,DWORD v)
{
    (void)d; u32 args[]={nine.device,i,(u32)k,v};
    return (HRESULT)n_device(n_obj(nine.device),69,args);
}

static HRESULT WINAPI stage(Device *d,DWORD i,D3DTEXTURESTAGESTATETYPE k,DWORD v)
{
    (void)d; u32 args[]={nine.device,i,(u32)k,v};
    return (HRESULT)n_device(n_obj(nine.device),67,args);
}

/* The SDK retains IDirect3DBaseTexture9 references across passes. The
 * adapter holds one guest reference until the last native release. */
typedef struct {
    IDirect3DBaseTexture9 iface;
    ULONG refs;
    u32 va;
} Texture;

static ULONG WINAPI tex_hold(IDirect3DBaseTexture9 *t) { return ++((Texture *)t)->refs; }
static ULONG WINAPI tex_drop(IDirect3DBaseTexture9 *t)
{
    Texture *p=(Texture *)t;
    if (--p->refs) return p->refs;
    if (!x_detaching) w_release(n_obj(p->va));
    free(p); return 0;
}
static D3DRESOURCETYPE WINAPI tex_kind(IDirect3DBaseTexture9 *t)
{
    return (D3DRESOURCETYPE)(n_obj(((Texture *)t)->va)->type-N_SURF+1);
}
static HRESULT WINAPI tex_query(IDirect3DBaseTexture9 *t,REFIID iid,void **out)
{
    if (!out) return E_POINTER;
    *out=NULL;
    if (!IsEqualIID(iid,&IID_IUnknown) && !IsEqualIID(iid,&IID_IDirect3DResource9) &&
        !IsEqualIID(iid,&IID_IDirect3DBaseTexture9)) return E_NOINTERFACE;
    tex_hold(t); *out=t; return S_OK;
}
static HRESULT WINAPI tex_device(IDirect3DBaseTexture9 *t,Device **out)
{
    (void)t; *out=x_device(); retain(*out); return S_OK;
}
static DWORD WINAPI tex_levels(IDirect3DBaseTexture9 *t)
{
    return n_obj(((Texture *)t)->va)->d3d9.levels;
}
static DWORD WINAPI tex_lod(IDirect3DBaseTexture9 *t)
{
    return n_obj(((Texture *)t)->va)->d3d9.lod;
}
static DWORD WINAPI tex_set_lod(IDirect3DBaseTexture9 *t,DWORD lod)
{
    WObject *o=n_obj(((Texture *)t)->va);
    u32 args[]={o->va,lod};
    return n_resource(o,11,args);
}
/* A lost device makes the SDK ask each texture for its pool. This slot is
 * the same in the 2D, volume and cube interfaces, with 32 or 28 bytes out. */
static HRESULT WINAPI tex_desc(IDirect3DBaseTexture9 *t,UINT level,void *out)
{
    WObject *o=n_obj(((Texture *)t)->va);
    u32 bytes=o->type==N_VTEX ? 28 : 32,alloc[]={0,bytes},p=w_heap(A_GlobalAlloc,alloc);
    if (!p) return E_OUTOFMEMORY;
    u32 args[]={o->va,level,p};
    HRESULT hr=(HRESULT)n_resource(o,17,args);
    if (!hr) memcpy(out,w_ptr(p,bytes,0),bytes);
    w_heap(A_GlobalFree,&p); return hr;
}
static struct {
    IDirect3DBaseTexture9Vtbl base;
    HRESULT (WINAPI *desc)(IDirect3DBaseTexture9 *,UINT,void *);
    void *rest[8];
} texture_table={{
    .QueryInterface=tex_query,.AddRef=tex_hold,.Release=tex_drop,.GetDevice=tex_device,
    .GetType=tex_kind,.GetLevelCount=tex_levels,.GetLOD=tex_lod,.SetLOD=tex_set_lod},.desc=tex_desc};

void *x_texture(u32 va)
{
    if (!va) return NULL;
    WObject *o=n_obj(va);
    if (o->type<N_TEX || o->type>N_CUBE) return NULL;
    Texture *t=calloc(1,sizeof *t);
    if (!t) return NULL;
    t->iface.lpVtbl=&texture_table.base; t->refs=1; t->va=va; ++o->refs;
    return t;
}

u32 x_texture_release(void *ptr)
{
    if (!ptr) return 0;
    Texture *p=ptr;
    u32 va=p->iface.lpVtbl==&texture_table.base ? p->va : 0;
    p->iface.lpVtbl->Release(&p->iface); return va;
}

static HRESULT WINAPI texture(Device *d,DWORD i,IDirect3DBaseTexture9 *tex)
{
    (void)d;
    if (i>=16 || (tex && tex->lpVtbl!=&texture_table.base)) return E_INVALIDARG;
    n_set(&nine.tex[i],tex ? ((Texture *)tex)->va : 0); return S_OK;
}

typedef struct {
    IDirect3DStateBlock9 iface;
    ULONG refs;
    Device9 snapshot;
} Block;

static ULONG WINAPI block_hold(IDirect3DStateBlock9 *b) { return ++((Block *)b)->refs; }
static ULONG WINAPI block_drop(IDirect3DStateBlock9 *b)
{
    Block *block=(Block *)b;
    if (--block->refs) return block->refs;
    if (!x_detaching) {
        n_set(&block->snapshot.vs,0); n_set(&block->snapshot.ps,0);
        for (u32 i=0;i<16;++i) n_set(block->snapshot.tex+i,0);
    }
    free(block);
    return 0;
}

static void copy_state(Device9 *dst,const Device9 *src)
{
    dst->ff=src->ff;
    memcpy(dst->world,src->world,sizeof dst->world);
    memcpy(dst->transform,src->transform,sizeof dst->transform);
    memcpy(dst->regs,src->regs,sizeof dst->regs);
    memcpy(dst->sampler,src->sampler,sizeof dst->sampler);
    n_set(&dst->vs,src->vs); n_set(&dst->ps,src->ps);
    for (u32 i=0;i<16;++i) n_set(dst->tex+i,src->tex[i]);
}

static HRESULT WINAPI apply(IDirect3DStateBlock9 *b)
{
    copy_state(&nine,&((Block *)b)->snapshot);
    return S_OK;
}

static HRESULT WINAPI capture(IDirect3DStateBlock9 *b)
{
    copy_state(&((Block *)b)->snapshot,&nine);
    return S_OK;
}

static HRESULT WINAPI block(Device *d,D3DSTATEBLOCKTYPE type,IDirect3DStateBlock9 **out)
{
    (void)d; (void)type;
    static IDirect3DStateBlock9Vtbl table={.AddRef=block_hold,.Release=block_drop,.Capture=capture,.Apply=apply};
    Block *b=calloc(1,sizeof *b);
    if (!b) return E_OUTOFMEMORY;
    complete(&table,sizeof table);
    b->refs=1; b->iface.lpVtbl=&table; *out=&b->iface;
    return capture(*out);
}

static HRESULT WINAPI validate(Device *d,DWORD *passes)
{
    (void)d;
    if (!passes) return E_INVALIDARG;
    *passes=1;
    return S_OK;
}

typedef struct {
    IDirect3DVertexDeclaration9 iface;
    ULONG refs;
    UINT count;
    D3DVERTEXELEMENT9 elements[65];
} Declaration;

static ULONG WINAPI decl_ref(IDirect3DVertexDeclaration9 *v) { return ++((Declaration *)v)->refs; }
static ULONG WINAPI decl_drop(IDirect3DVertexDeclaration9 *v)
{
    ULONG n=--((Declaration *)v)->refs;
    if (!n) free(v);
    return n;
}
static HRESULT WINAPI decl_get(IDirect3DVertexDeclaration9 *v,D3DVERTEXELEMENT9 *out,UINT *count)
{
    Declaration *p=(Declaration *)v;
    if (out && *count<p->count) return E_INVALIDARG;
    if (out) memcpy(out,p->elements,p->count*sizeof *out);
    *count=p->count; return S_OK;
}
static HRESULT WINAPI decl_make(Device *d,const D3DVERTEXELEMENT9 *e,IDirect3DVertexDeclaration9 **out)
{
    (void)d;
    static IDirect3DVertexDeclaration9Vtbl table={.AddRef=decl_ref,.Release=decl_drop,.GetDeclaration=decl_get};
    UINT n=0;
    while (n<65 && e[n].Stream!=255) ++n;
    if (!n || n==65) return E_INVALIDARG;
    Declaration *p=calloc(1,sizeof *p);
    if (!p) return E_OUTOFMEMORY;
    complete(&table,sizeof table);
    p->refs=1; p->iface.lpVtbl=&table; *out=&p->iface;
    p->count=n+1;
    memcpy(p->elements,e,p->count*sizeof *e);
    return S_OK;
}

static HRESULT WINAPI decl_set(Device *d,IDirect3DVertexDeclaration9 *v)
{
    /* SDK validation uses a temporary declaration. Draws retain the
     * guest stream declaration selected via device slot 87. */
    (void)d;
    return !v || ((Declaration *)v)->count ? S_OK : E_INVALIDARG;
}

static IDirect3DStateBlock9 *record;

static HRESULT WINAPI begin_block(Device *d)
{
    if (record) return E_INVALIDARG;
    return block(d,D3DSBT_ALL,&record);
}

static HRESULT WINAPI end_block(Device *d,IDirect3DStateBlock9 **out)
{
    if (!record) return E_INVALIDARG;
    HRESULT hr=block(d,D3DSBT_ALL,out);
    apply(record); block_drop(record); record=NULL;
    return hr;
}

static IDirect3DDevice9Vtbl methods={
    .BeginStateBlock=begin_block,.EndStateBlock=end_block,
    .CreateVertexDeclaration=decl_make,.SetVertexDeclaration=decl_set,
    .CreateStateBlock=block,.ValidateDevice=validate,
    .AddRef=retain,.Release=release,.GetDeviceCaps=caps,.GetCreationParameters=creation,
    .CreateVertexShader=make_vs,.CreatePixelShader=make_ps,.SetVertexShader=set_vs,.SetPixelShader=set_ps,
    .SetVertexShaderConstantF=vs_floats,.SetVertexShaderConstantI=vs_ints,.SetVertexShaderConstantB=vs_bools,
    .SetPixelShaderConstantF=ps_floats,.SetPixelShaderConstantI=ps_ints,.SetPixelShaderConstantB=ps_bools,
    .SetTransform=transform,.SetRenderState=render,.SetSamplerState=sampler,.SetTextureStageState=stage,.SetTexture=texture};
static Device adapter={&methods};

static HRESULT WINAPI device(Shader *s,Device **out) { (void)s; *out=&adapter; return S_OK; }

void *x_device(void)
{
    /* SDK calls use the Microsoft x64 ABI, callee ignores unused words. */
    complete(&methods,sizeof methods); complete(&texture_table,sizeof texture_table);
    return &adapter;
}
