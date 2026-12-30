/* ID3D12Device creation records double as the F6 reconstruction recipe. */
#include "bridge.h"

static HRESULT create_resource(Machine *m,Object *o,void **out)
{
    Resource *r=&o->res;
    const D3D12_CLEAR_VALUE *clear=r->optimized?&r->clear:NULL;
    D3D12_RESOURCE_STATES initial=(D3D12_RESOURCE_STATES)o->value;
    HRESULT hr=d12_share(m,o,out);
    if(FAILED(hr)) return hr;
    if(hr==S_OK){
        /* Made over guest memory. */
    }else if(o->parent){
        TRY(ID3D12Device_CreatePlacedResource(DEV,HOST(o->parent,HEAP),r->offset,&r->desc,
            initial,clear,&IID_ID3D12Resource,out));
    }else{
        TRY(ID3D12Device_CreateCommittedResource(DEV,&r->mem,r->flags,&r->desc,
            initial,clear,&IID_ID3D12Resource,out));
    }
    if(!r->states){
        ID3D12Resource_GetDesc((ID3D12Resource *)*out,&r->desc);
        /* WARP can return stack bytes in the two ABI padding gaps.
           Keep the driver fields, but never serialize those host bytes. */
        size_t first=sizeof r->desc.Dimension;
        size_t last=offsetof(D3D12_RESOURCE_DESC,Flags)+sizeof r->desc.Flags;
        memset((u8 *)&r->desc+first,0,offsetof(D3D12_RESOURCE_DESC,Alignment)-first);
        memset((u8 *)&r->desc+last,0,sizeof r->desc-last);
        UINT planes=1;
        if(r->desc.Dimension!=D3D12_RESOURCE_DIMENSION_BUFFER){
            D3D12_FEATURE_DATA_FORMAT_INFO f={r->desc.Format,0};
            TRY(ID3D12Device_CheckFeatureSupport(DEV,D3D12_FEATURE_FORMAT_INFO,&f,sizeof f));
            planes=f.PlaneCount;
        }
        r->subs=planes*r->desc.MipLevels;
        if(r->desc.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE3D) r->subs*=r->desc.DepthOrArraySize;
        r->states=w_alloc(m,4ull*r->subs);
        if(!r->states) return E_OUTOFMEMORY;
        for(UINT i=0;i<r->subs;i++) states(m,r)[i]=initial;
        if(r->desc.Dimension==D3D12_RESOURCE_DIMENSION_BUFFER) r->size=r->desc.Width;
        else ID3D12Device_GetCopyableFootprints(DEV,&r->desc,0,r->subs,0,NULL,NULL,NULL,&r->size);
        if(!r->size || r->size==UINT64_MAX) return E_INVALIDARG;
    }
    return S_OK;
}

HRESULT d12_build(Machine *m,Object *o)
{
    void **out=(void **)&renderer(m)->ptr[o->slot];
    switch(o->kind){
    case QUEUE:return ID3D12Device_CreateCommandQueue(DEV,&o->queue,&IID_ID3D12CommandQueue,out);
    case ALLOC:return ID3D12Device_CreateCommandAllocator(DEV,(D3D12_COMMAND_LIST_TYPE)o->value,
                                                         &IID_ID3D12CommandAllocator,out);
    case DESCRIPTORS:return ID3D12Device_CreateDescriptorHeap(DEV,&o->descriptors,&IID_ID3D12DescriptorHeap,out);
    case FENCE:return ID3D12Device_CreateFence(DEV,o->value,(D3D12_FENCE_FLAGS)o->size,&IID_ID3D12Fence,out);
    case QUERIES:return ID3D12Device_CreateQueryHeap(DEV,&o->queries,&IID_ID3D12QueryHeap,out);
    case HEAP:{
        HRESULT hr=d12_share(m,o,out);
        return hr==S_FALSE?ID3D12Device_CreateHeap(DEV,&o->heap,&IID_ID3D12Heap,out):hr;
    }
    case RESOURCE:return create_resource(m,o,out);
    case ROOT:return ID3D12Device_CreateRootSignature(DEV,(UINT)o->value,R(o->data,o->size),o->size,
                                                    &IID_ID3D12RootSignature,out);
    case GRAPHICS:case COMPUTE:return d12_pipeline(m,o,o->value,out);
    case INDIRECT:{
        D3D12_COMMAND_SIGNATURE_DESC sig={(UINT)o->size,1,IN12(D3D12_INDIRECT_ARGUMENT_DESC,o->data),(UINT)o->value};
        return ID3D12Device_CreateCommandSignature(DEV,&sig,NULL,&IID_ID3D12CommandSignature,out);
    }
    case LIST:{
        if(!o->parent){
            ID3D12Device4 *dev=NULL;
            TRY(ID3D12Device_QueryInterface(DEV,&IID_ID3D12Device4,(void **)&dev));
            HRESULT hr=ID3D12Device4_CreateCommandList1(dev,(UINT)o->value,(D3D12_COMMAND_LIST_TYPE)o->list.type,
                (D3D12_COMMAND_LIST_FLAGS)o->list.flags,&IID_ID3D12GraphicsCommandList,out);
            DROP(dev);return hr;
        }
        return ID3D12Device_CreateCommandList(DEV,(UINT)o->value,(D3D12_COMMAND_LIST_TYPE)o->list.type,
            HOST(o->parent,ALLOC),HOST(o->list.initial,0),&IID_ID3D12GraphicsCommandList,out);
    }
    default:return S_OK;
    }
}

static u32 feature(Machine *m,D3D12_FEATURE f,u64 p,UINT n)
{
    if(!p || !n || f==D3D12_FEATURE_QUERY_META_COMMAND) return ARG;
    if(f==D3D12_FEATURE_FEATURE_LEVELS){
        if(n!=sizeof(D3D12_FEATURE_DATA_FEATURE_LEVELS)) return ARG;
        D3D12_FEATURE_DATA_FEATURE_LEVELS *g=OUT12(D3D12_FEATURE_DATA_FEATURE_LEVELS,p),d=*g;
        if(!d.NumFeatureLevels || !d.pFeatureLevelsRequested) return ARG;
        d.pFeatureLevelsRequested=ARRAY12(D3D_FEATURE_LEVEL,g->pFeatureLevelsRequested,d.NumFeatureLevels);
        HRESULT hr=ID3D12Device_CheckFeatureSupport(DEV,f,&d,n);
        g->MaxSupportedFeatureLevel=d.MaxSupportedFeatureLevel;
        return HR(hr);
    }
    if(f==D3D12_FEATURE_PROTECTED_RESOURCE_SESSION_TYPES){
        if(n!=sizeof(D3D12_FEATURE_DATA_PROTECTED_RESOURCE_SESSION_TYPES)) return ARG;
        D3D12_FEATURE_DATA_PROTECTED_RESOURCE_SESSION_TYPES d=*IN12(D3D12_FEATURE_DATA_PROTECTED_RESOURCE_SESSION_TYPES,p);
        if(d.pTypes) d.pTypes=(GUID *)M((u64)d.pTypes,sizeof(GUID)*d.Count);
        return HR(ID3D12Device_CheckFeatureSupport(DEV,f,&d,n));
    }
    /* Keep host limits and format bits. This bridge has no DXR state objects,
       mesh dispatch, shading rates (list 5) or dynamic depth bias (list 9),
       even on an adapter that supports them. */
    void *data=M(p,n);
    HRESULT hr=ID3D12Device_CheckFeatureSupport(DEV,f,data,n);
    if(SUCCEEDED(hr)){
        if(f==D3D12_FEATURE_D3D12_OPTIONS5)
            ((D3D12_FEATURE_DATA_D3D12_OPTIONS5 *)data)->RaytracingTier=D3D12_RAYTRACING_TIER_NOT_SUPPORTED;
        if(f==D3D12_FEATURE_D3D12_OPTIONS7)
            ((D3D12_FEATURE_DATA_D3D12_OPTIONS7 *)data)->MeshShaderTier=D3D12_MESH_SHADER_TIER_NOT_SUPPORTED;
        if(f==D3D12_FEATURE_D3D12_OPTIONS6)
            ((D3D12_FEATURE_DATA_D3D12_OPTIONS6 *)data)->VariableShadingRateTier=D3D12_VARIABLE_SHADING_RATE_TIER_NOT_SUPPORTED;
        if(f==D3D12_FEATURE_D3D12_OPTIONS16)
            ((D3D12_FEATURE_DATA_D3D12_OPTIONS16 *)data)->DynamicDepthBiasSupported=FALSE;
    }
    return HR(hr);
}

static u32 resource(Machine *m,int placed,int extended)
{
    u64 a=A(1),p=A(3),clear=A(5);
    if(!a || !p || (extended && A(6))) return ARG;
    Object *heap=placed?d12_find(m,a,HEAP):NULL;
    if(placed && !heap) return ARG;
    Object *o=d12_new(m,RESOURCE);
    if(!o) return OOM;
    Resource *r=&o->res;
    if(heap){
        o->parent=hold(m,a);r->offset=A(2);
        r->mem=heap->heap.Properties;r->flags=heap->heap.Flags;
    }else{
        r->mem=*IN12(D3D12_HEAP_PROPERTIES,a);r->flags=(D3D12_HEAP_FLAGS)U(2);
    }
    r->desc=*IN12(D3D12_RESOURCE_DESC,p);o->value=U(4);
    if(clear){r->optimized=1;r->clear=*IN12(D3D12_CLEAR_VALUE,clear);}
    return d12_finish(m,o,A(6+extended),A(7+extended));
}

u64 d12_device(Machine *m,UINT k)
{
    u64 a=A(1),b=A(2),c=A(3);
    Object *o;
    if(k>=17 && k<=24) return d12_descriptor(m,k);
    switch(k){
    case 7:return ID3D12Device_GetNodeCount(DEV);
    case 8:case 10:case 11:case 14:case 28:case 54:{
        if(!a || (k==54 && b)) return ARG;
        UINT kind=k==8?QUEUE:k==10?GRAPHICS:k==11?COMPUTE:k==14?DESCRIPTORS:HEAP;
        o=d12_new(m,kind);
        if(!o) return OOM;
        if(kind==QUEUE) o->queue=*IN12(D3D12_COMMAND_QUEUE_DESC,a);
        else if(kind==HEAP) o->heap=*IN12(D3D12_HEAP_DESC,a);
        else if(kind==DESCRIPTORS){
            o->descriptors=*IN12(D3D12_DESCRIPTOR_HEAP_DESC,a);
            o->data=w_alloc(m,8ull*o->descriptors.NumDescriptors);
            if(!o->data){d12_drop(m,o->va);return OOM;}
        }else o->value=a;
        return k==54?d12_finish(m,o,c,A(4)):d12_finish(m,o,b,c);
    }
    case 9:
        o=d12_new(m,ALLOC);
        if(!o) return OOM;
        o->value=U(1);return d12_finish(m,o,b,c);
    case 12:case 51:{
        Object *p=d12_find(m,A(4),0);
        if(k==12 && (!d12_find(m,c,ALLOC) || (A(4) && (!p || (p->kind!=COMPUTE && p->kind!=GRAPHICS))))) return ARG;
        o=d12_new(m,LIST);
        if(!o) return OOM;
        o->value=U(1);o->list.type=U(2);
        if(k==51){
            o->list.closed=1;o->list.flags=U(3);
            return d12_finish(m,o,A(4),A(5));
        }
        o->parent=hold(m,c);o->list.initial=hold(m,A(4));
        return d12_finish(m,o,A(5),A(6));
    }
    case 13:return feature(m,(D3D12_FEATURE)U(1),b,U(3));
    case 15:return ID3D12Device_GetDescriptorHandleIncrementSize(DEV,(D3D12_DESCRIPTOR_HEAP_TYPE)U(1));
    case 16:
        if(!b || !c) return ARG;
        o=d12_new(m,ROOT);
        if(!o) return OOM;
        o->value=U(1);o->size=c;o->data=w_copy(m,R(b,c),c);
        if(!o->data){d12_drop(m,o->va);return OOM;}
        return d12_finish(m,o,A(4),A(5));
    case 25:
        if(!a || !A(4)) return 0;
        ID3D12Device_GetResourceAllocationInfo(DEV,OUT12(D3D12_RESOURCE_ALLOCATION_INFO,a),U(2),U(3),
            ARRAY12(D3D12_RESOURCE_DESC,A(4),U(3)));return a;
    case 26:
        if(a) ID3D12Device_GetCustomHeapProperties(DEV,OUT12(D3D12_HEAP_PROPERTIES,a),U(2),(D3D12_HEAP_TYPE)U(3));
        return a;
    case 27:case 29:case 53:return resource(m,k==29,k==53);
    case 34:case 35:case 46:return 0; /* The host keeps every object resident. */
    case 50:{
        Object *f=d12_find(m,A(4),FENCE);
        if(!f) return ARG;
        HRESULT hr=ID3D12Fence_Signal((ID3D12Fence *)HOST(f->va,FENCE),A(5));
        if(SUCCEEDED(hr)){f->pending=A(5);d12_fence(m,f,8);}
        return HR(hr);
    }
    case 39:
        if(!a) return ARG;
        o=d12_new(m,QUERIES);
        if(!o) return OOM;
        o->queries=*IN12(D3D12_QUERY_HEAP_DESC,a);return d12_finish(m,o,b,c);
    case 36:
        o=d12_new(m,FENCE);
        if(!o) return OOM;
        o->value=a;o->size=U(2);return d12_finish(m,o,c,A(4));
    case 37:return HR(ID3D12Device_GetDeviceRemovedReason(DEV));
    case 38:{
        if(!a) return ARG;
        UINT n=U(3);
        if(!n || n>D3D12_REQ_SUBRESOURCES || U(2)>D3D12_REQ_SUBRESOURCES-n){
            if(A(8)) PUT(A(8),8,UINT64_MAX);
            return ARG;
        }
        ID3D12Device_GetCopyableFootprints(DEV,IN12(D3D12_RESOURCE_DESC,a),U(2),n,A(4),
            A(5)?(D3D12_PLACED_SUBRESOURCE_FOOTPRINT *)M(A(5),n*sizeof(D3D12_PLACED_SUBRESOURCE_FOOTPRINT)):NULL,
            A(6)?(UINT *)M(A(6),4ull*n):NULL,A(7)?(UINT64 *)M(A(7),8ull*n):NULL,OUT12(UINT64,A(8)));
        return 0;
    }
    case 41:{
        if(A(4)) PUT(A(4),8,0);
        const D3D12_COMMAND_SIGNATURE_DESC *sig=IN12(D3D12_COMMAND_SIGNATURE_DESC,a);
        if(!sig || b || sig->NumArgumentDescs!=1 || !sig->pArgumentDescs) return ARG;
        const D3D12_INDIRECT_ARGUMENT_DESC *arg=IN12(D3D12_INDIRECT_ARGUMENT_DESC,sig->pArgumentDescs);
        UINT bytes;
        switch(arg->Type){
        case D3D12_INDIRECT_ARGUMENT_TYPE_DRAW:bytes=sizeof(D3D12_DRAW_ARGUMENTS);break;
        case D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED:bytes=sizeof(D3D12_DRAW_INDEXED_ARGUMENTS);break;
        case D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH:bytes=sizeof(D3D12_DISPATCH_ARGUMENTS);break;
        default:return UNSUPPORTED;
        }
        if(sig->ByteStride<bytes || sig->ByteStride%4) return ARG;
        o=d12_new(m,INDIRECT);
        if(!o) return OOM;
        o->data=w_copy(m,arg,sizeof(*arg));o->size=sig->ByteStride;o->value=sig->NodeMask;
        if(!o->data){d12_drop(m,o->va);return OOM;}
        return d12_finish(m,o,c,A(4));
    }
    case 47:{
        if(c) PUT(c,8,0);
        const D3D12_PIPELINE_STATE_STREAM_DESC *s=IN12(D3D12_PIPELINE_STATE_STREAM_DESC,a);
        if(!s || !s->pPipelineStateSubobjectStream || (u64)s->pPipelineStateSubobjectStream%8 ||
           !s->SizeInBytes || s->SizeInBytes%8 || s->SizeInBytes>65536) return ARG;
        o=d12_new(m,GRAPHICS);
        if(!o) return OOM;
        o->value=(u64)s->pPipelineStateSubobjectStream;o->size=s->SizeInBytes;
        return d12_finish(m,o,b,c);
    }
    case 43:if(a) ID3D12Device_GetAdapterLuid(DEV,OUT12(LUID,a));return a;
    default:return UNSUPPORTED;
    }
}
