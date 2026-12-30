/* Guest COM lifetime, dispatch and isolation from the base presenter. */
#include "bridge.h"

Obj *dx_find(Machine *m,u64 a)
{
    if(a<HEAP64 || a>m->d.brk-sizeof(Obj)) return NULL;
    Obj *o=object(m,a);
    if(o->va!=a || o->slot>=LIMIT || dx_state(m)->objects[o->slot]!=a) return NULL;
    return o;
}
void *dx_host(Machine *m,u64 a,u32 k)
{
    Obj *o=dx_find(m,a);
    if(!o || (k?o->kind!=k:!resource(o->kind))) return NULL;
    return gpu(m)->ptr[o->slot];
}
Obj *dx_new(Machine *m,u32 kind)
{
    Host *h=gpu(m);
    State *s=dx_state(m);
    u32 i=h->free_slot;
    while(i<LIMIT && s->objects[i]) i++;
    if(i==LIMIT) return NULL;
    u64 a=w_alloc(m,sizeof(Obj));
    if(!a) return NULL;
    Obj *o=object(m,a);
    o->va=a;o->vtable=s->vtable;o->kind=kind;o->refs=1;o->slot=i;
    s->objects[i]=a;h->free_slot=i+1;
    if(i>=s->high) s->high=i+1;
    return o;
}
u32 dx_drop(Machine *m,u64 a)
{
    if(!a) return 0;
    Obj *o=object(m,a);
    if(--o->refs) return o->refs;
    State *s=dx_state(m);
    Host *h=gpu(m);
    if(o->kind<=CHAIN){
        s->single[o->kind]=0;
        if(o->kind==CHAIN) dx_bind(m,&s->back,0);
    }
    dx_drop(m,o->parent);
    dx_forget(&h->shadow[o->slot]);
    DROP(h->ptr[o->slot]);h->ptr[o->slot]=NULL;
    s->objects[o->slot]=0;
    if(h->free_slot>o->slot) h->free_slot=o->slot;
    w_free(m,o->bytes);w_free(m,o->layout);w_free(m,a);
    return 0;
}
void dx_bind(Machine *m,u64 *slot,u64 a)
{
    if(a) object(m,a)->refs++;
    dx_drop(m,*slot);*slot=a;
}
u32 dx_give(Machine *m,u64 a,u64 out)
{
    if(!out) return INVALID;
    if(a) object(m,a)->refs++;
    PUT(out,8,a);return 0;
}
u32 dx_single(Machine *m,u32 k,u64 out)
{
    if(!out) return INVALID;
    State *s=dx_state(m);
    if(s->single[k]) return dx_give(m,s->single[k],out);
    Obj *o=dx_new(m,k);
    if(!o) return OOM;
    s->single[k]=o->va;PUT(out,8,o->va);return 0;
}

void dx_close(Machine *m)
{
    Host *h=gpu(m);
    if(!h) return;
    for(UINT i=0;i<LIMIT;i++){dx_forget(&h->shadow[i]);DROP(h->ptr[i]);}
    DROP(h->stage);DROP(h->frame);DROP(h->guest);DROP(h->ctx);DROP(h->dev);
    DROP(h->output);DROP(h->adapter);
    free(h);m->gpu=NULL;m->capture_gpu=NULL;
}
int dx_open(Machine *m)
{
    if(!DEV || !DC) return 0;
    Host *h=calloc(1,sizeof *h);
    if(!h) return 0;
    m->gpu=h;m->release=dx_close;
    IDXGIDevice *dx=NULL;
    if(FAILED(ID3D11Device_QueryInterface(DEV,&IID_IDXGIDevice,(void **)&dx))) goto failed;
    HRESULT hr=IDXGIDevice_GetAdapter(dx,&h->adapter);
    DROP(dx);
    if(FAILED(hr)) goto failed;
    IDXGIAdapter_EnumOutputs(h->adapter,0,&h->output);
    if(FAILED(ID3D11Device_QueryInterface(DEV,&IID_ID3D11Device1,(void **)&h->dev)) ||
       FAILED(ID3D11DeviceContext_QueryInterface(DC,&IID_ID3D11DeviceContext1,(void **)&h->ctx))) goto failed;
    D3D_FEATURE_LEVEL level=ID3D11Device_GetFeatureLevel(DEV);
    if(FAILED(ID3D11Device1_CreateDeviceContextState(h->dev,0,&level,1,D3D11_SDK_VERSION,
              &IID_ID3D11Device,NULL,&h->guest))) goto failed;
    return 1;
failed:
    dx_close(m);return 0;
}

static u64 method(Machine *m)
{
    UINT k=(UINT)((m->cpu.rip-TOKEN)/8);
    Obj *o=dx_find(m,A(0));
    if(!o || k>=SLOTS) return INVALID;
    if(!k) return dx_query(m,o,A(1),A(2));
    if(k==1) return ++o->refs;
    if(k==2) return dx_drop(m,o->va);
    if(o->kind==BYTECODE) return k==3?o->bytes:k==4?o->length:UNSUPPORTED;
    if(o->kind==DEVICE) return dx_device(m,k);
    if(o->kind==CHAIN) return dx_swap(m,k);
    if(o->kind<DEVICE) return dx_gi(m,o,k);
    if(o->kind!=CTX) return dx_child(m,o,k);
    if(dx_unchanged(m,k)) return 0;
    /* The present thread may touch any binding between two guest calls. */
    Host *h=gpu(m);
    ID3DDeviceContextState *base=NULL;
    gfx_lock();
    ID3D11DeviceContext1_SwapDeviceContextState(h->ctx,h->guest,&base);
    u32 result=dx_context(m,k);
    ID3D11DeviceContext1_SwapDeviceContextState(h->ctx,base,NULL);
    DROP(base);
    gfx_unlock();
    return result;
}

static u32 select_level(Machine *m,UINT *selected)
{
    if(!DEV || U(6)!=D3D11_SDK_VERSION) return INVALID;
    if(A(0) && (!GET(m->d.scratch+80,8) || A(0)!=dx_state(m)->single[ADAPTER])) return INVALID;
    UINT max_level=ID3D11Device_GetFeatureLevel(DEV);
    UINT level=min(D3D_FEATURE_LEVEL_11_0,max_level);
    if(A(0) && U(1)!=D3D_DRIVER_TYPE_UNKNOWN) return INVALID;
    if(A(4) || U(5)){
        if(!U(5) || !w_try_ptr(m,A(4),4ull*U(5),0)) return INVALID;
        level=0;
        for(UINT i=0;i<U(5);i++){
            UINT f=(UINT)GET(A(4)+4ull*i,4);
            switch(f){
            case D3D_FEATURE_LEVEL_9_1:case D3D_FEATURE_LEVEL_9_2:case D3D_FEATURE_LEVEL_9_3:
            case D3D_FEATURE_LEVEL_10_0:case D3D_FEATURE_LEVEL_10_1:
            case D3D_FEATURE_LEVEL_11_0:case D3D_FEATURE_LEVEL_11_1:
            case D3D_FEATURE_LEVEL_12_0:case D3D_FEATURE_LEVEL_12_1:case D3D_FEATURE_LEVEL_12_2:
                if(!level && f<=max_level) level=f;
                break;
            default:return INVALID;
            }
        }
        if(!level) return HR(DXGI_ERROR_UNSUPPORTED);
    }
    *selected=level;
    return 0;
}

u64 w_d3d11(Machine *m,const char *name)
{
    int combined=IS("D3D11CreateDeviceAndSwapChain");
    UINT level=0;
    if(combined || IS("D3D11CreateDevice")){
        u32 hr=select_level(m,&level);
        if(hr) return hr;
        /* A feature-level probe must not claim the shared renderer. */
        UINT first=combined?9:7;
        if(!A(first) && !A(first+2) && (!combined || !A(8))){
            if(A(first+1)) PUT(A(first+1),4,level);
            return S_FALSE;
        }
    }
    if(m->gpu && m->release!=dx_close) return FAILDX;
    if(!m->gpu && !dx_open(m)) return FAILDX;
    if(!GET(m->d.scratch+80,8)){
        u64 a=w_alloc(m,sizeof(State)),v=w_alloc(m,8*SLOTS);
        if(!a || !v) return OOM;
        PUT(m->d.scratch+80,8,a);
        dx_state(m)->vtable=v;
        dx_state(m)->pipe.mask=UINT_MAX;
        for(UINT i=0;i<4;i++) dx_state(m)->pipe.factors[i]=1;
        for(UINT i=0;i<SLOTS;i++) PUT(v+8*i,8,TOKEN+8*i);
        m->gpu_size=dx_bytes;m->gpu_io=dx_store;
    }
    State *s=dx_state(m);
    if(IS("@dispatch")) return method(m);
    if(IS("D3DCompile")) return dx_compile(m);
    if(!strncmp(name,"CreateDXGIFactory",17)){
        UINT i=IS("CreateDXGIFactory2")?1:0;
        return dx_interface(m,FACTORY,A(i),A(i+1));
    }
    if(!level) return UNSUPPORTED;
    s->level=level;
    s->flags=U(3);s->latency=3;
    UINT j=combined?9:7;
    if(combined && A(8)){
        u32 result=dx_chain(m,A(7),A(8),0,0);
        if(result) return result;
    }
    if(A(j) && dx_single(m,DEVICE,A(j))) return OOM;
    if(A(j+1)) PUT(A(j+1),4,s->level);
    if(A(j+2) && dx_single(m,CTX,A(j+2))) return OOM;
    return 0;
}
