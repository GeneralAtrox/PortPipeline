/* Descriptors match Win64 except nested pointers. Keep shader and semantic
   bytes in the arena so a restored device can rebuild its complete graph. */
#include "bridge.h"

static const UINT sizes[]={
    0,0,0,0,0,0,0,0,
    sizeof(D3D11_BUFFER_DESC),sizeof(D3D11_TEXTURE1D_DESC),sizeof(D3D11_TEXTURE2D_DESC),
    sizeof(D3D11_TEXTURE3D_DESC),sizeof(D3D11_SHADER_RESOURCE_VIEW_DESC),
    sizeof(D3D11_UNORDERED_ACCESS_VIEW_DESC),sizeof(D3D11_RENDER_TARGET_VIEW_DESC),
    sizeof(D3D11_DEPTH_STENCIL_VIEW_DESC),0,0,0,0,0,0,0,
    sizeof(D3D11_BLEND_DESC),sizeof(D3D11_DEPTH_STENCIL_DESC),sizeof(D3D11_RASTERIZER_DESC),
    sizeof(D3D11_SAMPLER_DESC),sizeof(D3D11_QUERY_DESC),0,
    sizeof(D3D11_BLEND_DESC1),sizeof(D3D11_RASTERIZER_DESC1)
};
static u32 layout(Machine *m,Obj *o,ID3D11InputLayout **out)
{
    D3D11_INPUT_ELEMENT_DESC desc[32];
    memcpy(desc,R(o->layout,o->count*sizeof *desc),o->count*sizeof *desc);
    for(UINT i=0;i<o->count;i++) desc[i].SemanticName=STR((u64)desc[i].SemanticName);
    return HR(ID3D11Device_CreateInputLayout(DEV,desc,o->count,R(o->bytes,o->length),o->length,out));
}

u32 dx_create(Machine *m,Obj *o,const D3D11_SUBRESOURCE_DATA *init)
{
    Host *h=gpu(m);
    void *out=&h->ptr[o->slot];
    ID3D11Resource *res=HOST(o->parent,0);
    Desc *d=&o->d;
    HRESULT hr=E_NOTIMPL;
#define SHADER(k,t) case k:hr=ID3D11Device_Create##t##Shader(DEV,R(o->bytes,o->length),o->length,NULL,out);break
#define VIEW(k,t,f) case k:hr=ID3D11Device_Create##t##View(DEV,res,o->count?&d->f:NULL,out); \
    if(SUCCEEDED(hr)) {ID3D11##t##View_GetDesc((ID3D11##t##View *)h->ptr[o->slot],&d->f);} break
    switch(o->kind){
    case BUF:hr=ID3D11Device_CreateBuffer(DEV,&d->buf,init,out);break;
    case TEX1:hr=ID3D11Device_CreateTexture1D(DEV,&d->t1,init,out);break;
    case TEX2:hr=ID3D11Device_CreateTexture2D(DEV,&d->t2,init,out);break;
    case TEX3:hr=ID3D11Device_CreateTexture3D(DEV,&d->t3,init,out);break;
    VIEW(SRV,ShaderResource,srv);
    VIEW(UAV,UnorderedAccess,uav);
    VIEW(RTV,RenderTarget,rtv);
    VIEW(DSV,DepthStencil,dsv);
    case LAYOUT:return layout(m,o,out);
    SHADER(VS,Vertex);
    SHADER(GS,Geometry);
    SHADER(PS,Pixel);
    SHADER(HS,Hull);
    SHADER(DS,Domain);
    SHADER(CS,Compute);
    case BLEND:hr=ID3D11Device_CreateBlendState(DEV,&d->blend,out);break;
    case DEPTH:hr=ID3D11Device_CreateDepthStencilState(DEV,&d->depth,out);break;
    case RASTER:hr=ID3D11Device_CreateRasterizerState(DEV,&d->raster,out);break;
    case SAMPLER:hr=ID3D11Device_CreateSamplerState(DEV,&d->sampler,out);break;
    case QUERY:hr=ID3D11Device_CreateQuery(DEV,&d->query,out);break;
    case BLEND1:hr=ID3D11Device1_CreateBlendState1(h->dev,&d->blend1,out);break;
    case RASTER1:hr=ID3D11Device1_CreateRasterizerState1(h->dev,&d->raster1,out);break;
    }
    if(SUCCEEDED(hr) && resource(o->kind)) dx_seed(m,o,init);
    return HR(hr);
}

static u32 shader(Machine *m,Obj *o)
{
    int il=o->kind==LAYOUT;
    u64 src=A(il?3:1),len=A(il?4:2);
    if(!src || !len || len>CAP64 || (!il && A(3))) return INVALID;
    o->length=len;o->bytes=w_copy(m,R(src,len),len);
    if(!o->bytes) return OOM;
    if(il){
        o->count=U(2);
        if(!o->count || o->count>32 || !A(1)) return INVALID;
        u64 size=o->count*sizeof(D3D11_INPUT_ELEMENT_DESC),total=size;
        for(UINT i=0;i<o->count;i++)
            total+=strlen(STR(GET(A(1)+i*sizeof(D3D11_INPUT_ELEMENT_DESC),8)))+1;
        o->layout=w_alloc(m,total);
        if(!o->layout) return OOM;
        memcpy(M(o->layout,size),R(A(1),size),size);
        for(UINT i=0;i<o->count;i++){
            u64 at=o->layout+i*sizeof(D3D11_INPUT_ELEMENT_DESC);
            char *str=STR(GET(at,8));
            size_t n=strlen(str)+1;
            memcpy(M(o->layout+size,n),str,n);
            PUT(at,8,o->layout+size);size+=n;
        }
    }
    return dx_create(m,o,NULL);
}

static u32 init_resource(Machine *m,Obj *o,u64 a)
{
    UINT n=dx_subs(o);
    if(!n || n>30720) return INVALID;
    if(!a) return dx_create(m,o,NULL);
    D3D11_SUBRESOURCE_DATA *data=malloc(n*sizeof *data);
    if(!data) return OOM;
    memcpy(data,R(a,n*sizeof *data),n*sizeof *data);
    u32 result=INVALID;
    for(UINT i=0;i<n;i++){
        Shape t=dx_shape(o,i);
        UINT row=data[i].SysMemPitch,slice=data[i].SysMemSlicePitch;
        if(!t.row || !data[i].pSysMem || (t.rows>1 && row<t.row)) goto done;
        u64 bytes=t.row+(t.rows-1ull)*row;
        /* Slices may interleave: a colour strip stores its tiles side by side. */
        data[i].pSysMem=R((u64)data[i].pSysMem,bytes+(t.depth-1ull)*slice);
    }
    if(o->kind==BUF && o->d.buf.Usage==D3D11_USAGE_DYNAMIC){
        o->bytes=w_copy(m,data->pSysMem,o->d.buf.ByteWidth);
        if(!o->bytes){result=OOM;goto done;}
    }
    result=dx_create(m,o,data);
done:
    free(data);return result;
}

u32 dx_device(Machine *m,UINT k)
{
    static const u8 kinds[]={0,0,0,BUF,TEX1,TEX2,TEX3,SRV,UAV,RTV,DSV,LAYOUT,
        VS,GS,0,PS,HS,DS,CS,0,BLEND,DEPTH,RASTER,SAMPLER,QUERY};
    UINT kind=k<sizeof kinds?kinds[k]:k==45?BLEND1:k==46?RASTER1:0;
    u64 a=A(1),b=A(2);
    if(!kind){
        switch(k){
        case 29:return HR(ID3D11Device_CheckFormatSupport(DEV,(DXGI_FORMAT)a,DX_OUT(UINT,b)));
        case 30:return HR(ID3D11Device_CheckMultisampleQualityLevels(DEV,(DXGI_FORMAT)a,(UINT)b,DX_OUT(UINT,A(3))));
        case 33:
            if(!U(3) || !w_try_ptr(m,b,U(3),1)) return INVALID;
            return HR(ID3D11Device_CheckFeatureSupport(DEV,(D3D11_FEATURE)a,M(b,U(3)),U(3)));
        case 35:return 0;
        case 37:return dx_state(m)->level;
        case 38:return dx_state(m)->flags;
        case 39:return HR(ID3D11Device_GetDeviceRemovedReason(DEV));
        case 40:case 43:return dx_single(m,CTX,a);
        default:return UNSUPPORTED;
        }
    }
    u64 out=A(kind<=DSV?3:kind==LAYOUT?5:kind<=CS?4:2);
    if(out) PUT(out,8,0);
    if(!a) return INVALID;
    Obj *o=dx_new(m,kind);
    if(!o) return OOM;
    u32 hr;
    if(kind>=LAYOUT && kind<=CS) hr=shader(m,o);
    else if(kind>=SRV && kind<=DSV){
        if(!HOST(a,0)){dx_drop(m,o->va);return INVALID;}
        dx_bind(m,&o->parent,a);
        if(b){memcpy(&o->d,R(b,sizes[kind]),sizes[kind]);o->count=1;}
        hr=dx_create(m,o,NULL);
    }else{
        memcpy(&o->d,R(a,sizes[kind]),sizes[kind]);
        hr=resource(kind)?init_resource(m,o,b):dx_create(m,o,NULL);
    }
    if(hr || !out){dx_drop(m,o->va);return hr?hr:S_FALSE;}
    PUT(out,8,o->va);return 0;
}

u32 dx_child(Machine *m,Obj *o,UINT k)
{
    u64 a=A(1);
    if(o->kind==BYTECODE) return UNSUPPORTED;
    if(k==3) return dx_single(m,DEVICE,a);
    if(k==5) return 0;
    if(resource(o->kind)){
        if(k==7 && a){PUT(a,4,o->kind-BUF+1);return 0;}
        if(k==8){o->priority=(UINT)a;return 0;}
        if(k==9) return o->priority;
    }
    if(k==7 && o->parent) return dx_give(m,o->parent,a);
    if(k==7 && o->kind==QUERY) return ID3D11Query_GetDataSize((ID3D11Query *)HOST(o->va,QUERY));
    if(a && sizes[o->kind] && k==(resource(o->kind)?10u:o->kind<=DSV || o->kind==QUERY?8u:7u)){
        memcpy(M(a,sizes[o->kind]),&o->d,sizes[o->kind]);return 0;
    }
    return UNSUPPORTED;
}
