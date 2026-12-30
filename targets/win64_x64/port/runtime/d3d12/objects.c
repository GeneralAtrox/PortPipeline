/* Shared guest vtable, typed object slots and COM identity. */
#include "dxc_guest.h"
#include "fault.h"

Object *d12_find(Machine *m,u64 a,UINT k)
{
    if(a<HEAP64 || a>m->d.brk-sizeof(Object)) return NULL;
    Object *o=obj(m,a);
    if(o->va!=a || o->slot>=LIMIT || d12_slot(m,o->slot)!=a) return NULL;
    return !k || o->kind==k?o:NULL;
}
void *d12_ptr(Machine *m,u64 a,UINT k)
{
    Object *o=d12_find(m,a,k);
    return o?renderer(m)->ptr[o->slot]:NULL;
}
Object *d12_new(Machine *m,UINT k)
{
    State *s=state(m);
    Renderer *h=renderer(m);
    UINT i=h->next;
    while(i<LIMIT && s->objects[i]) i++;
    if(i==LIMIT) return NULL;
    u64 a=w_alloc(m,sizeof(Object));
    if(!a) return NULL;
    Object *o=obj(m,a);
    o->vtable=s->table;o->va=a;o->kind=k;o->slot=i;o->refs=1;o->serial=++s->serial;
    s->objects[i]=a;h->next=i+1;
    if(s->high<=i) s->high=i+1;
    return o;
}
UINT d12_drop(Machine *m,u64 a)
{
    if(!a) return 0;
    Object *o=obj(m,a);
    if(--o->refs) return o->refs;
    Renderer *h=renderer(m);
    State *s=state(m);
    if(o->kind<=CHAIN) s->one[o->kind]=0;
    if(o->kind==CHAIN){
        if(FAILED(d12_drain(m))) m->cpu.trap=1;
        d12_close_frames(h);
        for(UINT i=0;i<s->modern.BufferCount;i++){d12_drop(m,s->back[i]);s->back[i]=0;}
        s->modern.BufferCount=s->submitted=0;
    }
    if(o->kind==RESOURCE){
        if(!d12_shared(m,o)) w_free(m,o->res.shadow);
        w_free(m,o->res.states);
    }
    if(o->kind==FENCE) d12_free_events(m,o);
    if(o->kind==DESCRIPTORS) d12_free_views(m,o);
    if(o->kind==LIST) d12_drop(m,o->list.initial);
    if(o->kind==GRAPHICS || o->kind==COMPUTE || o->kind==DESERIALIZER || o->kind==LEGACY) d12_free_pipeline(m,o);
    free(h->uploaded[o->slot]);h->uploaded[o->slot]=NULL;h->deferred[o->slot]=0;
    DROP(h->ptr[o->slot]);h->ptr[o->slot]=NULL;
    d12_unshare(m,o);
    s->objects[o->slot]=0;
    if(h->next>o->slot) h->next=o->slot;
    d12_drop(m,o->parent);
    w_free(m,o->data);w_free(m,a);return 0;
}

#define IID_IS(x) IsEqualIID(id,&IID_##x)
static int supports(Machine *m,UINT k,const IID *id)
{
    if(IID_IS(IUnknown)) return 1;
    int child=(k>=QUEUE && k<=INDIRECT) || k==QUERIES;
    if((k==DEVICE || child) && IID_IS(ID3D12Object)) return 1;
    if(child && IID_IS(ID3D12DeviceChild)) return 1;
    if(child && k!=LIST && k!=ROOT && IID_IS(ID3D12Pageable)) return 1;
    switch(k){
    case FACTORY:return IID_IS(IDXGIFactory) || IID_IS(IDXGIFactory1) || IID_IS(IDXGIFactory2) ||
        IID_IS(IDXGIFactory3) || IID_IS(IDXGIFactory4) || IID_IS(IDXGIFactory5) || IID_IS(IDXGIFactory6);
    case ADAPTER:return IID_IS(IDXGIAdapter) || IID_IS(IDXGIAdapter1);
    case OUTPUT:return IID_IS(IDXGIObject) || IID_IS(IDXGIOutput) || IID_IS(IDXGIOutput1) || IID_IS(IDXGIOutput2) ||
        IID_IS(IDXGIOutput3) || IID_IS(IDXGIOutput4) || IID_IS(IDXGIOutput5) || IID_IS(IDXGIOutput6);
    case CHAIN:return IID_IS(IDXGISwapChain) || IID_IS(IDXGISwapChain1) ||
        IID_IS(IDXGISwapChain2) || IID_IS(IDXGISwapChain3) || IID_IS(IDXGISwapChain4);
    case DEVICE:{
        if(IID_IS(ID3D12Device)) return 1;
        if(!DEV || !(IID_IS(ID3D12Device1) || IID_IS(ID3D12Device2) || IID_IS(ID3D12Device3) ||
                     IID_IS(ID3D12Device4) || IID_IS(ID3D12Device5))) return 0;
        IUnknown *iface=NULL;
        if(FAILED(ID3D12Device_QueryInterface(DEV,id,(void **)&iface))) return 0;
        DROP(iface);return 1;
    }
    case ALLOC:return IID_IS(ID3D12CommandAllocator);
    case QUEUE:return IID_IS(ID3D12CommandQueue);
    case LIST:return IID_IS(ID3D12GraphicsCommandList) || IID_IS(ID3D12CommandList);
    case DESCRIPTORS:return IID_IS(ID3D12DescriptorHeap);
    case HEAP:return IID_IS(ID3D12Heap);
    case RESOURCE:return IID_IS(ID3D12Resource);
    case ROOT:return IID_IS(ID3D12RootSignature);
    case GRAPHICS:case COMPUTE:return IID_IS(ID3D12PipelineState);
    case FENCE:return IID_IS(ID3D12Fence);
    case DESERIALIZER:return IID_IS(ID3D12VersionedRootSignatureDeserializer);
    case LEGACY:return IID_IS(ID3D12RootSignatureDeserializer);
    case INDIRECT:return IID_IS(ID3D12CommandSignature);
    case QUERIES:return IID_IS(ID3D12QueryHeap);
    case BYTECODE:return IID_IS(ID3D10Blob);
    default:return 0;
    }
}
u32 d12_query(Machine *m,Object *o,u64 iid,u64 out)
{
    if(!out || !o) return ARG;
    PUT(out,8,0);
    if(iid && !supports(m,o->kind,IN12(IID,iid))) return NOFACE;
    PUT(out,8,hold(m,o->va));return 0;
}
u32 d12_single(Machine *m,UINT k,u64 iid,u64 out)
{
    if(out) PUT(out,8,0);
    if(iid && !supports(m,k,IN12(IID,iid))) return NOFACE;
    if(!out) return k==DEVICE?S_FALSE:ARG;
    u64 *a=&state(m)->one[k];
    if(*a) return d12_query(m,obj(m,*a),0,out);
    Object *o=d12_new(m,k);
    if(!o) return OOM;
    *a=o->va;PUT(out,8,*a);return 0;
}
u32 d12_finish(Machine *m,Object *o,u64 iid,u64 out)
{
    if(out) PUT(out,8,0);
    HRESULT hr=(!iid || !supports(m,o->kind,IN12(IID,iid)))?E_NOINTERFACE:d12_build(m,o);
    if(FAILED(hr) || !out){d12_drop(m,o->va);return FAILED(hr)?HR(hr):S_FALSE;}
    PUT(out,8,o->va);return 0;
}

static u64 method(Machine *m,Object *o,UINT k)
{
    u64 a=A(0),b=A(1),c=A(2);
    if(!k) return b?d12_query(m,o,b,c):ARG;
    if(k==1) return ++o->refs;
    if(k==2) return d12_drop(m,a);
    if(o->kind==DESERIALIZER || o->kind==LEGACY) return d12_description(m,o,k);
    if(o->kind==BYTECODE) return k==3?o->data:k==4?o->size:UNSUPPORTED;
    if(o->kind==OUTPUT) return d12_output(m,o,k);
    if(o->kind==FACTORY || o->kind==ADAPTER || o->kind==CHAIN) return d12_gi(m,o,k);
    if(k==6) return 0; /* SetName: guest debug labels have no host identity. */
    if(o->kind==DEVICE) return d12_device(m,k);
    if(k==7) return d12_single(m,DEVICE,b,c);
    switch(o->kind){
    case QUEUE:return d12_queue(m,o,k);
    case FENCE:return d12_fence(m,o,k);
    case ALLOC:if(k==8) return HR(ID3D12CommandAllocator_Reset((ID3D12CommandAllocator *)HOST(a,ALLOC)));break;
    case LIST:return d12_list(m,o,k);
    case RESOURCE:return d12_resource(m,o,k);
    case HEAP:if(b && k==8){*OUT12(D3D12_HEAP_DESC,b)=o->heap;return b;}break;
    case DESCRIPTORS:
        if(k==8 && b){*OUT12(D3D12_DESCRIPTOR_HEAP_DESC,b)=o->descriptors;return b;}
        if((k==9 || k==10) && b){PUT(b,8,d12_handle(o,k==10));return b;}
        break;
    }
    return UNSUPPORTED;
}
static u64 dispatch(Machine *m)
{
    UINT k=(UINT)((m->cpu.rip-DX12PROC)/8);
    Object *o=d12_find(m,A(0),0);
    if(!o || k>=SLOTS) return ARG;
    if(!w_import_log) return method(m,o,k);
    u64 args[5]={A(0),A(1),A(2),A(3),A(4)};
    u32 kind=o->kind;
    u64 result=method(m,o,k);
    w_log_method(m,kind,k,args,result);
    return result;
}

u64 w_d3d12(Machine *m,const char *name)
{
    /* System32 D3D12 ordinal 102: HRESULT (REFIID, void **).
       No debug layer is exposed in the guest. Never return host COM pointers. */
    if(IS("D3D12GetDebugInterface")){
        if(!A(1)) return 0x80004003u;
        PUT(A(1),8,0);return A(0)?0x80004002u:0x80070057u;
    }
    /* A null-output capability check must leave WGL/D3D11 available.
       Query the same base adapter as d12_open without allocating queues. */
    if(IS("D3D12CreateDevice") && !A(0) && A(2) && !A(3)){
        if(!g_gfx.dev) return HR(E_FAIL);
        const IID *id=IN12(IID,A(2));
        if(!(IID_IS(ID3D12Device) || IID_IS(ID3D12Device1) || IID_IS(ID3D12Device2) ||
             IID_IS(ID3D12Device3) || IID_IS(ID3D12Device4) || IID_IS(ID3D12Device5) ||
             IID_IS(IUnknown) || IID_IS(ID3D12Object))) return NOFACE;
        IDXGIDevice *base=NULL;
        IDXGIAdapter *adapter=NULL;
        HRESULT hr=ID3D11Device_QueryInterface(g_gfx.dev,&IID_IDXGIDevice,(void **)&base);
        if(SUCCEEDED(hr)) hr=IDXGIDevice_GetAdapter(base,&adapter);
        if(SUCCEEDED(hr)) hr=D3D12CreateDevice((IUnknown *)adapter,(D3D_FEATURE_LEVEL)U(1),id,NULL);
        DROP(adapter);DROP(base);return HR(hr);
    }
    m->dx12_service=w_d3d12;
    if(IS("DxcCreateInstance")) return dxc_create(m);
    if(IS("@dispatch") && m->cpu.rip>=DXC_PROC) return dxc_dispatch(m);
#if defined(W64_VAMPIRE_SURVIVORS) && defined(W64_D3D11)
    /* Stage 6 selects Unity's D3D11 renderer. Its DXGI adapters and swap
       chains must belong to the same device as D3D11CreateDevice. */
    if(!strncmp(name,"CreateDXGIFactory",17) && (!m->gpu || m->gpu_io!=d12_store))
        return w_d3d11(m,name);
#endif
    if(m->gpu && m->gpu_io!=d12_store) return HR(DXGI_ERROR_UNSUPPORTED);
    if(!state(m)){
        u64 a=w_alloc(m,sizeof(State)),v=w_alloc(m,8*SLOTS);
        if(!a || !v) return OOM;
        PUT(m->d.scratch+88,8,a);state(m)->table=v;
        for(UINT i=0;i<SLOTS;i++) PUT(v+i*8,8,DX12PROC+i*8);
    }
    if(!m->gpu){
        HRESULT hr=d12_open(m);
        if(FAILED(hr)) return HR(hr);
    }
    if(m->live && !w_import_log){
        m->live->record=d12_parallel;
        m->live->publish=d12_publish;
    }
    if(IS("@dispatch")) return dispatch(m);
    if(!strncmp(name,"CreateDXGIFactory",17)){
        UINT i=IS("CreateDXGIFactory2")?1:0;
        return d12_single(m,FACTORY,A(i),A(i+1));
    }
    if(IS("D3D12CreateDevice")){
        if(A(3)) PUT(A(3),8,0);
        if(A(0) && !d12_find(m,A(0),ADAPTER)) return ARG;
        HRESULT hr=d12_init(m,U(1));
        if(FAILED(hr)) return HR(hr);
        return d12_single(m,DEVICE,A(2),A(3));
    }
    if(IS("D3D12SerializeRootSignature")) return d12_serialize(m,0);
    if(IS("D3D12SerializeVersionedRootSignature")) return d12_serialize(m,1);
    if(IS("D3D12CreateRootSignatureDeserializer")) return d12_deserialize(m,0);
    if(IS("D3D12CreateVersionedRootSignatureDeserializer")) return d12_deserialize(m,1);
    return UNSUPPORTED;
}
