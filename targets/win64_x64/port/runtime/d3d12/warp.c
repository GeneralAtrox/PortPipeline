/* Use the adapter selected by port/base, including its WARP device.
   The private direct queue is reserved for snapshot transfers. */
#include "bridge.h"

static void destroy(Machine *m)
{
    Renderer *h=renderer(m);
    if(!h) return;
    if(h->sync) (void)d12_drain(m);
    d12_close_frames(h);
    for(UINT i=0;i<LIMIT;i++){DROP(h->ptr[i]);DROP(h->backing[i]);free(h->uploaded[i]);}
    DROP(h->ctx);
    DROP(h->cmd);DROP(h->alloc);DROP(h->queue);DROP(h->sync);
    DROP(h->dev);DROP(h->adapter);
    free(h);m->gpu=NULL;
}
HRESULT d12_open(Machine *m)
{
    if(m->release) m->release(m);
    if(!g_gfx.dev) return E_FAIL;
    Renderer *h=calloc(1,sizeof *h);
    if(!h) return E_OUTOFMEMORY;
    IDXGIDevice *base=NULL;
    IDXGIAdapter *adapter=NULL;
    HRESULT hr=ID3D11Device_QueryInterface(g_gfx.dev,&IID_IDXGIDevice,(void **)&base);
    if(SUCCEEDED(hr)) hr=IDXGIDevice_GetAdapter(base,&adapter);
    if(SUCCEEDED(hr)) hr=IDXGIAdapter_QueryInterface(adapter,&IID_IDXGIAdapter1,(void **)&h->adapter);
    DROP(base);DROP(adapter);
    if(FAILED(hr)){free(h);return hr;}
    m->gpu=h;m->release=destroy;m->gpu_size=d12_size;m->gpu_io=d12_store;
    m->before_restore=destroy;m->capture_gpu=d12_capture;return S_OK;
}
HRESULT d12_init(Machine *m,UINT level)
{
    Renderer *h=renderer(m);
    if(h->dev){
        if(level<=state(m)->level) return S_OK;
        return D3D12CreateDevice((IUnknown *)h->adapter,(D3D_FEATURE_LEVEL)level,&IID_ID3D12Device,NULL);
    }
    d12_debug_layer();
    TRY(D3D12CreateDevice((IUnknown *)h->adapter,(D3D_FEATURE_LEVEL)level,&IID_ID3D12Device,(void **)&h->dev));
    d12_debug_log(m);
    D3D12_COMMAND_QUEUE_DESC q={0};
    TRY(ID3D12Device_CreateCommandQueue(DEV,&q,&IID_ID3D12CommandQueue,(void **)&h->queue));
    TRY(ID3D12Device_CreateCommandAllocator(DEV,q.Type,&IID_ID3D12CommandAllocator,(void **)&h->alloc));
    TRY(ID3D12Device_CreateCommandList(DEV,0,q.Type,h->alloc,NULL,&IID_ID3D12GraphicsCommandList,(void **)&h->cmd));
    TRY(ID3D12GraphicsCommandList_Close(h->cmd));
    TRY(ID3D12Device_CreateFence(DEV,0,D3D12_FENCE_FLAG_SHARED,&IID_ID3D12Fence,(void **)&h->sync));
    state(m)->level=level;return S_OK;
}
HRESULT d12_wait(Machine *m,ID3D12CommandQueue *q)
{
    Renderer *h=renderer(m);
    ++h->ticket;
    TRY(ID3D12CommandQueue_Signal(q,h->sync,h->ticket));
    TRY(ID3D12Fence_SetEventOnCompletion(h->sync,h->ticket,NULL));
    return ID3D12Device_GetDeviceRemovedReason(DEV);
}
HRESULT d12_begin(Machine *m)
{
    Renderer *h=renderer(m);
    TRY(ID3D12CommandAllocator_Reset(h->alloc));
    return ID3D12GraphicsCommandList_Reset(h->cmd,h->alloc,NULL);
}
HRESULT d12_end(Machine *m,ID3D12CommandQueue *q)
{
    Renderer *h=renderer(m);
    TRY(ID3D12GraphicsCommandList_Close(h->cmd));
    ID3D12CommandList *cmd=(ID3D12CommandList *)h->cmd;
    ID3D12CommandQueue_ExecuteCommandLists(q,1,&cmd);
    return d12_wait(m,q);
}
void d12_barrier(ID3D12GraphicsCommandList *cmd,ID3D12Resource *p,UINT sub,D3D12_RESOURCE_STATES before,D3D12_RESOURCE_STATES after)
{
    if(before==after) return;
    D3D12_RESOURCE_BARRIER b={0};
    b.Transition.pResource=p;b.Transition.Subresource=sub;
    b.Transition.StateBefore=before;b.Transition.StateAfter=after;
    ID3D12GraphicsCommandList_ResourceBarrier(cmd,1,&b);
}
HRESULT d12_buffer(Machine *m,u64 bytes,int upload,ID3D12Resource **out)
{
    D3D12_HEAP_PROPERTIES mem={0};
    mem.Type=upload?D3D12_HEAP_TYPE_UPLOAD:D3D12_HEAP_TYPE_READBACK;
    mem.CreationNodeMask=mem.VisibleNodeMask=1;
    D3D12_RESOURCE_DESC d={0};
    d.Width=bytes;d.Height=d.MipLevels=d.DepthOrArraySize=1;d.SampleDesc.Count=1;
    d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return ID3D12Device_CreateCommittedResource(DEV,&mem,D3D12_HEAP_FLAG_NONE,&d,
        upload?D3D12_RESOURCE_STATE_GENERIC_READ:D3D12_RESOURCE_STATE_COPY_DEST,
        NULL,&IID_ID3D12Resource,(void **)out);
}
