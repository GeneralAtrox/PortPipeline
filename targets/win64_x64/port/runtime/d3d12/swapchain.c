/* Each slot has its own fence. D3D12 signals odd values after the copy,
   D3D11 signals even values after consuming it. Neither queue can advance
   the completion of another slot or of a synchronous snapshot transfer. */
#include "bridge.h"
#include "../core/pacing.h"

void d12_close_frames(Renderer *h)
{
    for(UINT i=0;i<FLIGHTS;i++){
        Flight *f=h->ring+i;
        DROP(f->cmd);DROP(f->alloc);DROP(f->shared);DROP(f->frame);DROP(f->done);DROP(f->sync);
    }
    memset(h->ring,0,sizeof h->ring);
    DROP(h->stage);h->stage=NULL;h->frame=NULL;h->shared=NULL;h->cursor=0;
}
static HRESULT share(Machine *m,ID3D11Device5 *dev,Flight *f,int fence)
{
    HANDLE handle=NULL;
    ID3D12DeviceChild *child=fence?(ID3D12DeviceChild *)f->sync:(ID3D12DeviceChild *)f->frame;
    TRY(ID3D12Device_CreateSharedHandle(DEV,child,NULL,GENERIC_ALL,NULL,&handle));
    HRESULT hr=fence?ID3D11Device5_OpenSharedFence(dev,handle,&IID_ID3D11Fence,(void **)&f->done):
        ID3D11Device5_OpenSharedResource1(dev,handle,&IID_ID3D11Texture2D,(void **)&f->shared);
    CloseHandle(handle);return hr;
}
static HRESULT prepare(Machine *m,Flight *f)
{
    Renderer *h=renderer(m);
    if(!f->frame){
        Resource *r=&obj(m,state(m)->back[0])->res;
        D3D12_RESOURCE_DESC d=r->desc;
        d.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET|D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
        TRY(ID3D12Device_CreateCommittedResource(DEV,&r->mem,D3D12_HEAP_FLAG_SHARED,&d,
            D3D12_RESOURCE_STATE_COMMON,NULL,&IID_ID3D12Resource,(void **)&f->frame));
    }
    if(!m->post_gpu || f->shared) return S_OK;
    if(!f->alloc) TRY(ID3D12Device_CreateCommandAllocator(DEV,D3D12_COMMAND_LIST_TYPE_DIRECT,
        &IID_ID3D12CommandAllocator,(void **)&f->alloc));
    if(!f->cmd){
        TRY(ID3D12Device_CreateCommandList(DEV,0,D3D12_COMMAND_LIST_TYPE_DIRECT,f->alloc,NULL,
            &IID_ID3D12GraphicsCommandList,(void **)&f->cmd));
        TRY(ID3D12GraphicsCommandList_Close(f->cmd));
    }
    if(!f->sync) TRY(ID3D12Device_CreateFence(DEV,0,D3D12_FENCE_FLAG_SHARED,&IID_ID3D12Fence,(void **)&f->sync));
    if(!h->ctx) TRY(ID3D11DeviceContext_QueryInterface(g_gfx.ctx,&IID_ID3D11DeviceContext4,(void **)&h->ctx));
    ID3D11Device5 *dev=NULL;
    TRY(ID3D11Device_QueryInterface(g_gfx.dev,&IID_ID3D11Device5,(void **)&dev));
    HRESULT hr=f->done?S_OK:share(m,dev,f,1);
    if(SUCCEEDED(hr)) hr=share(m,dev,f,0);
    DROP(dev);return hr;
}
HRESULT d12_frame(Machine *m)
{
    Renderer *h=renderer(m);
    d12_close_frames(h);
    return state(m)->modern.BufferCount?prepare(m,h->ring):S_OK;
}
static HRESULT handoff(Renderer *h,Flight *f,int done)
{
#ifdef W64_D3D12
    gfx_lock();
#endif
    HRESULT hr=done?ID3D11DeviceContext4_Signal(h->ctx,f->done,f->ticket+1):
                    ID3D11DeviceContext4_Wait(h->ctx,f->done,f->ticket);
    if(done) ID3D11DeviceContext4_Flush(h->ctx);
#ifdef W64_D3D12
    gfx_unlock();
#endif
    if(done && SUCCEEDED(hr)) ++f->ticket;
    return hr;
}
static u32 resize(Machine *m,DXGI_SWAP_CHAIN_DESC desc,DXGI_SWAP_CHAIN_DESC1 d)
{
    State *s=state(m);
    if(!d.Width) d.Width=m->d.ww?m->d.ww:1280;
    if(!d.Height) d.Height=m->d.wh?m->d.wh:720;
    if(!d.BufferCount) d.BufferCount=1;
    if(!d.SampleDesc.Count) d.SampleDesc.Count=1;
    if(d.Width>16384 || d.Height>16384 || d.BufferCount>BUFFERS || d.SampleDesc.Count!=1 ||
       (d.Format!=24 && d.Format!=28 && d.Format!=29 && d.Format!=87 && d.Format!=91)) return HR(DXGI_ERROR_UNSUPPORTED);
    u64 buffers[BUFFERS]={0};
    u64 fb=w_alloc(m,4ull*d.Width*d.Height);
    if(!fb) return OOM;
    HRESULT hr=S_OK;
    for(UINT i=0;i<d.BufferCount;i++){
        Object *o=d12_new(m,RESOURCE);
        if(!o){hr=E_OUTOFMEMORY;break;}
        buffers[i]=o->va;
        Resource *r=&o->res;
        r->mem.Type=D3D12_HEAP_TYPE_DEFAULT;
        r->mem.VisibleNodeMask=r->mem.CreationNodeMask=1;
        r->desc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        r->desc.Width=d.Width;r->desc.Height=d.Height;r->desc.Format=d.Format;
        r->desc.DepthOrArraySize=r->desc.MipLevels=1;r->desc.SampleDesc.Count=1;
        r->desc.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        if(d.BufferUsage&DXGI_USAGE_UNORDERED_ACCESS) r->desc.Flags|=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        /* The original single-target fixture has no flip/barrier protocol. */
        if(d.BufferCount==1 && d.SwapEffect==DXGI_SWAP_EFFECT_DISCARD) o->value=D3D12_RESOURCE_STATE_RENDER_TARGET;
        hr=d12_build(m,o);
        if(FAILED(hr)) break;
    }
    if(FAILED(hr)){
        for(UINT i=0;i<d.BufferCount;i++) d12_drop(m,buffers[i]);
        w_free(m,fb);return HR(hr);
    }
    for(UINT i=0;i<s->modern.BufferCount;i++) d12_drop(m,s->back[i]);
    memcpy(s->back,buffers,sizeof buffers);
    desc.BufferDesc.Width=d.Width;desc.BufferDesc.Height=d.Height;desc.BufferDesc.Format=d.Format;
    desc.SampleDesc=d.SampleDesc;desc.BufferUsage=d.BufferUsage;desc.BufferCount=d.BufferCount;
    desc.SwapEffect=d.SwapEffect;desc.Flags=d.Flags;
    s->modern=d;s->desc=desc;s->index=s->submitted=0;
    w_free(m,m->d.framebuffer);m->d.framebuffer=fb;m->d.width=d.Width;m->d.height=d.Height;
    return HR(d12_frame(m));
}
static HRESULT post(Machine *m)
{
    State *s=state(m);
    Renderer *h=renderer(m);
    Object *o=obj(m,s->back[s->index]);
    ID3D12Resource *back=RES(o->va);
    ID3D12CommandQueue *q=HOST(obj(m,s->one[CHAIN])->parent,QUEUE);
    D3D12_RESOURCE_STATES before=states(m,&o->res)[0];
    Flight *f=h->ring+h->cursor;
    TRY(prepare(m,f));
    if(f->ticket){
        u64 completed=ID3D12Fence_GetCompletedValue(f->sync);
        if(completed==UINT64_MAX || (f->ticket&1)) return DXGI_ERROR_DEVICE_REMOVED;
        if(completed<f->ticket) TRY(ID3D12Fence_SetEventOnCompletion(f->sync,f->ticket,NULL));
    }
    ID3D12GraphicsCommandList *cmd=m->post_gpu?f->cmd:h->cmd;
    if(m->post_gpu){
        TRY(ID3D12CommandAllocator_Reset(f->alloc));
        TRY(ID3D12GraphicsCommandList_Reset(cmd,f->alloc,NULL));
    }else TRY(d12_begin(m));
    d12_barrier(cmd,back,0,before,D3D12_RESOURCE_STATE_COPY_SOURCE);
    ID3D12GraphicsCommandList_CopyResource(cmd,f->frame,back);
    d12_barrier(cmd,back,0,D3D12_RESOURCE_STATE_COPY_SOURCE,before);
    if(m->post_gpu){
        TRY(ID3D12GraphicsCommandList_Close(cmd));
        ID3D12CommandList *list=(ID3D12CommandList *)cmd;
        ID3D12CommandQueue_ExecuteCommandLists(q,1,&list);
        TRY(ID3D12CommandQueue_Signal(q,f->sync,f->ticket+1));
        ++f->ticket;
        TRY(handoff(h,f,0));
        h->cursor=(h->cursor+1)%FLIGHTS;
    }else TRY(d12_end(m,q));
    h->frame=f->frame;h->shared=f->shared;
    s->submitted=1;s->index=(s->index+1)%s->modern.BufferCount;
    if(!m->post_gpu && !d12_capture(m)) return E_FAIL;
    w_refresh(&m->d);
    if(m->mix_frame) m->mix_frame(m);
    if(m->post_gpu){
        m->post_gpu(m,h->shared);
        TRY(handoff(h,f,1));
    }else if(m->present) m->present(m);
    /* A worker that presents lets the host take this frame before its next. */
    m->posted=1;w_shown(m);
    return S_OK;
}

static u32 chain(Machine *m,UINT k)
{
    State *s=state(m);
    u64 queue=A(1),a=k==10?A(2):A(3),out=k==10?A(3):A(6);
    Object *q=d12_find(m,queue,QUEUE);
    if(!q || q->queue.Type!=D3D12_COMMAND_LIST_TYPE_DIRECT || !a || !out || s->one[CHAIN]) return ARG;
    DXGI_SWAP_CHAIN_DESC desc={0};
    DXGI_SWAP_CHAIN_DESC1 d={0};
    if(k==10){
        desc=*IN12(DXGI_SWAP_CHAIN_DESC,a);
        d.Width=desc.BufferDesc.Width;d.Height=desc.BufferDesc.Height;d.Format=desc.BufferDesc.Format;
        d.SampleDesc=desc.SampleDesc;d.BufferUsage=desc.BufferUsage;d.BufferCount=desc.BufferCount;
        d.SwapEffect=desc.SwapEffect;d.Flags=desc.Flags;
    }else{
        d=*IN12(DXGI_SWAP_CHAIN_DESC1,a);desc.Windowed=TRUE;desc.OutputWindow=(HWND)A(2);
        if(A(4)){
            DXGI_SWAP_CHAIN_FULLSCREEN_DESC f=*IN12(DXGI_SWAP_CHAIN_FULLSCREEN_DESC,A(4));
            desc.Windowed=f.Windowed;desc.BufferDesc.RefreshRate=f.RefreshRate;
            desc.BufferDesc.Scaling=f.Scaling;desc.BufferDesc.ScanlineOrdering=f.ScanlineOrdering;
        }
    }
    u32 hr=d12_single(m,CHAIN,0,out);
    if(hr) return hr;
    Object *chainObject=obj(m,s->one[CHAIN]);
    chainObject->parent=hold(m,queue);
    s->latency=1;
    if(d.Flags&DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT){
        /* The host bounds outstanding copies when acquiring a slot. */
        chainObject->data=w_alloc(m,8);
        if(!chainObject->data){d12_drop(m,chainObject->va);PUT(out,8,0);return OOM;}
        PUT(chainObject->data,4,1);PUT(chainObject->data+4,4,1);
    }
    hr=resize(m,desc,d);
    if(hr){d12_drop(m,s->one[CHAIN]);PUT(out,8,0);}
    return hr;
}
u64 d12_gi(Machine *m,Object *o,UINT k)
{
    State *s=state(m);
    u64 a=A(1),b=A(2),c=A(3);
    if(o->kind==FACTORY){
        if(k==7 || k==12 || k==26 || k==27 || k==29){
            u64 out=k==29?A(4):k==26?c:b;
            if(!out) return ARG;
            PUT(out,8,0);
            if(k==29 && U(2)>DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE) return ARG;
            if(k==7 || k==12 || k==29){
                if(U(1)) return HR(DXGI_ERROR_NOT_FOUND);
                return d12_single(m,ADAPTER,k==29?c:0,out);
            }
            DXGI_ADAPTER_DESC1 desc={0};
            HRESULT hr=IDXGIAdapter1_GetDesc1(renderer(m)->adapter,&desc);
            if(FAILED(hr)) return HR(hr);
            if(k==26){
                if(memcmp(&desc.AdapterLuid,&a,sizeof(LUID))) return HR(DXGI_ERROR_NOT_FOUND);
                return d12_single(m,ADAPTER,b,out);
            }
            if(!(desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)) return HR(DXGI_ERROR_NOT_FOUND);
            return d12_single(m,ADAPTER,a,out);
        }
        if(k==8){s->window=a;return 0;}
        if(k==9 && a){PUT(a,8,s->window);return 0;}
        if(k==10 || k==15) return chain(m,k);
        if(k==13) return 1;
        if(k==28 && !U(1) && b && U(3)==4){PUT(b,4,0);return 0;}
    }
    if(k==6) return d12_single(m,FACTORY,a,b);
    if(o->kind==ADAPTER){
        if((k==8 || k==10) && a){
            DXGI_ADAPTER_DESC1 desc={0};
            HRESULT hr=IDXGIAdapter1_GetDesc1(renderer(m)->adapter,&desc);
            size_t n=k==8?sizeof(DXGI_ADAPTER_DESC):sizeof desc;
            if(SUCCEEDED(hr)) memcpy(M(a,n),&desc,n);
            return HR(hr);
        }
        if(k!=7) return UNSUPPORTED;
        if(!U(1)) return d12_new_output(m,o,b);
        if(b) PUT(b,8,0);
        return HR(DXGI_ERROR_NOT_FOUND);
    }
    DXGI_SWAP_CHAIN_DESC1 d=s->modern;
    switch(k){
    case 7:return d12_single(m,DEVICE,a,b);
    case 8:case 22:return U(2)&DXGI_PRESENT_TEST?0:HR(post(m));
    case 9:return U(1)<d.BufferCount?d12_query(m,obj(m,s->back[U(1)]),b,c):ARG;
    case 10:s->desc.Windowed=!U(1);return 0;
    case 11:if(a) PUT(a,4,!s->desc.Windowed);if(b) PUT(b,8,0);return 0;
    case 12:if(a) *OUT12(DXGI_SWAP_CHAIN_DESC,a)=s->desc;return a?0:ARG;
    case 13:case 39:
        if((d.Flags^U(5))&DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT)
            return HR(DXGI_ERROR_INVALID_CALL);
        for(UINT i=0;i<d.BufferCount;i++)
            if(obj(m,s->back[i])->refs>1) return HR(DXGI_ERROR_INVALID_CALL);
        if(U(1)) d.BufferCount=U(1);
        if(d.BufferCount>BUFFERS) return ARG;
        if(k==39){
            const UINT *nodes=ARRAY12(UINT,A(6),d.BufferCount);
            const u64 *queues=ARRAY12(u64,A(7),d.BufferCount);
            for(UINT i=0;i<d.BufferCount;i++)
                if((nodes && nodes[i]>1) || (queues && queues[i]!=o->parent))
                    return HR(DXGI_ERROR_UNSUPPORTED);
        }
        HRESULT hr=d12_drain(m);
        if(FAILED(hr)) return HR(hr);
        d.Width=U(2);d.Height=U(3);
        if(U(4)) d.Format=(DXGI_FORMAT)U(4);
        d.Flags=U(5);return resize(m,s->desc,d);
    case 15:{
        u32 result=d12_single(m,ADAPTER,0,a);
        if(result) return result;
        u64 adapter=GET(a,8);
        result=d12_new_output(m,obj(m,adapter),a);d12_drop(m,adapter);return result;
    }
    case 17:if(a) PUT(a,4,m->d.frames);return 0;
    case 18:if(a) *OUT12(DXGI_SWAP_CHAIN_DESC1,a)=d;return a?0:ARG;
    case 20:if(a) PUT(a,8,s->desc.OutputWindow);return 0;
    case 31:
        if(!o->data) return HR(DXGI_ERROR_INVALID_CALL);
        if(!U(1) || U(1)>16) return ARG;
        s->latency=U(1);return 0;
    case 32:
        if(!o->data) return HR(DXGI_ERROR_INVALID_CALL);
        if(!a) return ARG;
        PUT(a,4,s->latency);return 0;
    case 33:return o->data;
    case 36:return s->index;
    case 37:if(!b) return ARG;PUT(b,4,U(1)==0);return 0;
    case 38:return U(1)?HR(DXGI_ERROR_UNSUPPORTED):0;
    case 40:return 0; /* HDR metadata is a hint; the display stays SDR. */
    default:return UNSUPPORTED;
    }
}
