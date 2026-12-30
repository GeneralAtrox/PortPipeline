/* Freestanding translated input. Never executes on the host CPU directly. */
#define COBJMACROS
#include <d3d12.h>
#include <dxgi1_6.h>
int _fltused;
#define RET(x) (void **)&(x)
#define TEST(x) do{if(!(x)) return __LINE__;}while(0)
#define OK(x) TEST(SUCCEEDED(x))
typedef struct Case {
    D3D12_SHADER_BYTECODE code[6];
    UINT offset,bits,layout;
    HRESULT classic,stream;
} Case;
typedef struct Batch {
    UINT count,sm,wave,native16,rt,mesh;
    Case cases[1];
} Batch;
static ID3D12Device *dev;
static ID3D12Device2 *dev2;
static ID3D12RootSignature *root;
static ID3D12PipelineState *draw,*dispatch,*retained[2];
static D3D12_DESCRIPTOR_RANGE1 ranges[8];
static D3D12_ROOT_PARAMETER1 params[2];
static D3D12_VERSIONED_ROOT_SIGNATURE_DESC version;
static D3D12_GRAPHICS_PIPELINE_STATE_DESC g;
static D3D12_COMPUTE_PIPELINE_STATE_DESC c;
static D3D12_INPUT_ELEMENT_DESC inputs[]={
    {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,0,0},
    {"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,12,0,0}};
#define PART(T,N) union {struct {UINT tag;T data;}; UINT64 alignment;} N
typedef struct Graphics {
    PART(ID3D12RootSignature *,root);
    PART(D3D12_SHADER_BYTECODE,vs);
    PART(D3D12_SHADER_BYTECODE,ps);
    PART(D3D12_SHADER_BYTECODE,gs);
    PART(D3D12_SHADER_BYTECODE,hs);
    PART(D3D12_SHADER_BYTECODE,ds);
    PART(D3D12_BLEND_DESC,blend);
    PART(UINT,mask);
    PART(D3D12_RASTERIZER_DESC,raster);
    PART(D3D12_DEPTH_STENCIL_DESC,depth);
    PART(D3D12_INPUT_LAYOUT_DESC,input);
    PART(D3D12_INDEX_BUFFER_STRIP_CUT_VALUE,cut);
    PART(D3D12_PRIMITIVE_TOPOLOGY_TYPE,topology);
    PART(struct D3D12_RT_FORMAT_ARRAY,rt);
    PART(DXGI_FORMAT,format);
    PART(DXGI_SAMPLE_DESC,sample);
    PART(D3D12_PIPELINE_STATE_FLAGS,flags);
} Graphics;
static Graphics gs;
static struct Compute {PART(ID3D12RootSignature *,root);PART(D3D12_SHADER_BYTECODE,cs);} cs;
static int signature(UINT v)
{
    for(UINT i=0;i<8;i++){
        ranges[i].RangeType=(D3D12_DESCRIPTOR_RANGE_TYPE)(i/2);
        ranges[i].NumDescriptors=i<4?64:16;
        ranges[i].RegisterSpace=i%2;
        ranges[i].OffsetInDescriptorsFromTableStart=D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
    }
    params[0].DescriptorTable.NumDescriptorRanges=6;params[0].DescriptorTable.pDescriptorRanges=ranges;
    params[1].DescriptorTable.NumDescriptorRanges=2;params[1].DescriptorTable.pDescriptorRanges=ranges+6;
    version.Version=(D3D_ROOT_SIGNATURE_VERSION)v;
    if(v==2){
        version.Desc_1_1.Flags=D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        version.Desc_1_1.NumParameters=2;version.Desc_1_1.pParameters=params;
    }
    ID3DBlob *blob;
    OK(D3D12SerializeVersionedRootSignature(&version,&blob,NULL));
    void *data=ID3D10Blob_GetBufferPointer(blob);
    SIZE_T length=ID3D10Blob_GetBufferSize(blob);
    ID3D12VersionedRootSignatureDeserializer *reader;
    OK(D3D12CreateVersionedRootSignatureDeserializer(data,length,&IID_ID3D12VersionedRootSignatureDeserializer,RET(reader)));
    const D3D12_VERSIONED_ROOT_SIGNATURE_DESC *desc=reader->lpVtbl->GetUnconvertedRootSignatureDesc(reader);
    TEST(desc && (UINT)desc->Version==v);
    OK(reader->lpVtbl->GetRootSignatureDescAtVersion(reader,D3D_ROOT_SIGNATURE_VERSION_1_0,&desc));
    if(v==2){
        TEST(desc->Desc_1_0.pParameters[0].DescriptorTable.pDescriptorRanges[1].RegisterSpace==1);
        OK(ID3D12Device_CreateRootSignature(dev,0,data,length,&IID_ID3D12RootSignature,RET(root)));
    }
    reader->lpVtbl->Release(reader);ID3D10Blob_Release(blob);
    return 0;
}
#define TAG(field,type) gs.field.tag=D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_##type
static int pipeline(Case *p,UINT synthetic)
{
    ID3D12PipelineState *old=NULL,*stream=NULL;
    D3D12_PIPELINE_STATE_STREAM_DESC desc;
    UINT compute=p->code[5].BytecodeLength!=0;
    if(compute){
        c.pRootSignature=root;c.CS=p->code[5];
        p->classic=ID3D12Device_CreateComputePipelineState(dev,&c,&IID_ID3D12PipelineState,RET(old));
        cs.root.data=root;cs.cs.tag=D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_CS;cs.cs.data=c.CS;
        desc.SizeInBytes=sizeof cs;desc.pPipelineStateSubobjectStream=&cs;
    }else{
        g.pRootSignature=root;
        g.VS=p->code[0];g.PS=p->code[1];g.GS=p->code[2];g.HS=p->code[3];g.DS=p->code[4];
        g.SampleMask=~0u;g.SampleDesc.Count=1;
        g.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;g.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
        g.BlendState.RenderTarget[0].RenderTargetWriteMask=15;
        g.InputLayout.NumElements=p->layout;g.InputLayout.pInputElementDescs=p->layout?inputs:NULL;
        g.PrimitiveTopologyType=g.HS.BytecodeLength?D3D12_PRIMITIVE_TOPOLOGY_TYPE_PATCH:
            g.GS.BytecodeLength?D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT:D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        g.NumRenderTargets=g.PS.BytecodeLength!=0;
        g.RTVFormats[0]=g.NumRenderTargets?DXGI_FORMAT_R8G8B8A8_UNORM:DXGI_FORMAT_UNKNOWN;
        p->classic=ID3D12Device_CreateGraphicsPipelineState(dev,&g,&IID_ID3D12PipelineState,RET(old));
        gs.root.data=root;
        TAG(vs,VS);gs.vs.data=g.VS;TAG(ps,PS);gs.ps.data=g.PS;TAG(gs,GS);gs.gs.data=g.GS;
        TAG(hs,HS);gs.hs.data=g.HS;TAG(ds,DS);gs.ds.data=g.DS;
        TAG(blend,BLEND);gs.blend.data.RenderTarget[0].RenderTargetWriteMask=15;
        TAG(mask,SAMPLE_MASK);gs.mask.data=g.SampleMask;
        TAG(raster,RASTERIZER);gs.raster.data.FillMode=g.RasterizerState.FillMode;
        gs.raster.data.CullMode=g.RasterizerState.CullMode;
        TAG(depth,DEPTH_STENCIL);TAG(input,INPUT_LAYOUT);gs.input.data=g.InputLayout;
        TAG(cut,IB_STRIP_CUT_VALUE);TAG(topology,PRIMITIVE_TOPOLOGY);gs.topology.data=g.PrimitiveTopologyType;
        TAG(rt,RENDER_TARGET_FORMATS);gs.rt.data.NumRenderTargets=g.NumRenderTargets;gs.rt.data.RTFormats[0]=g.RTVFormats[0];
        TAG(format,DEPTH_STENCIL_FORMAT);TAG(sample,SAMPLE_DESC);gs.sample.data=g.SampleDesc;TAG(flags,FLAGS);
        desc.SizeInBytes=sizeof gs;desc.pPipelineStateSubobjectStream=&gs;
    }
    p->stream=ID3D12Device2_CreatePipelineState(dev2,&desc,&IID_ID3D12PipelineState,RET(stream));
    if(old) ID3D12PipelineState_Release(old);
    if(synthetic){
        TEST(SUCCEEDED(p->classic) && SUCCEEDED(p->stream));
        if(compute) dispatch=stream;else draw=stream;
    }else if(stream){
        if(!retained[compute]) retained[compute]=stream;
        else ID3D12PipelineState_Release(stream);
    }
    return 0;
}
static int features(Batch *batch)
{
#define FEATURE(tag,name) OK(ID3D12Device_CheckFeatureSupport(dev,D3D12_FEATURE_##tag,&name,sizeof(name)))
#define OPT(n) D3D12_FEATURE_DATA_D3D12_OPTIONS##n opt##n;FEATURE(D3D12_OPTIONS##n,opt##n)
    OPT();OPT(1);OPT(2);OPT(3);OPT(4);OPT(5);OPT(6);OPT(7);
    D3D12_FEATURE_DATA_SHADER_MODEL sm={D3D_SHADER_MODEL_6_6};
    D3D12_FEATURE_DATA_ROOT_SIGNATURE rs={D3D_ROOT_SIGNATURE_VERSION_1_1};
    D3D12_FEATURE_DATA_FORMAT_SUPPORT fmt={DXGI_FORMAT_R8G8B8A8_UNORM};
    D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS ms={DXGI_FORMAT_R8G8B8A8_UNORM,1};
    D3D12_FEATURE_DATA_ARCHITECTURE1 arch={0};
    D3D_FEATURE_LEVEL levels[]={D3D_FEATURE_LEVEL_11_0,D3D_FEATURE_LEVEL_12_0};
    D3D12_FEATURE_DATA_FEATURE_LEVELS fl={2,levels};
    FEATURE(SHADER_MODEL,sm);FEATURE(ROOT_SIGNATURE,rs);FEATURE(FORMAT_SUPPORT,fmt);
    FEATURE(MULTISAMPLE_QUALITY_LEVELS,ms);FEATURE(ARCHITECTURE1,arch);FEATURE(FEATURE_LEVELS,fl);
    batch->sm=sm.HighestShaderModel;batch->wave=opt1.WaveOps;batch->native16=opt4.Native16BitShaderOpsSupported;
    batch->rt=opt5.RaytracingTier;batch->mesh=opt7.MeshShaderTier;
    TEST(!batch->rt && !batch->mesh && ms.NumQualityLevels && (fmt.Support1&D3D12_FORMAT_SUPPORT1_RENDER_TARGET));
    TEST(rs.HighestVersion>=2 && fl.MaxSupportedFeatureLevel>=D3D_FEATURE_LEVEL_11_0);
    return 0;
}
static ID3D12CommandQueue *queues[3];
static ID3D12GraphicsCommandList *lists[3];
static ID3D12CommandSignature *indirect[3];
static D3D12_COMMAND_LIST_TYPE types[]={D3D12_COMMAND_LIST_TYPE_COPY,D3D12_COMMAND_LIST_TYPE_DIRECT,
                                       D3D12_COMMAND_LIST_TYPE_COMPUTE};
static D3D12_COMMAND_QUEUE_DESC queueDesc;
static D3D12_INDIRECT_ARGUMENT_DESC argument;
static D3D12_COMMAND_SIGNATURE_DESC sig={0,1,&argument,0};
static DXGI_SWAP_CHAIN_DESC1 swap={8,8,DXGI_FORMAT_R8G8B8A8_UNORM,FALSE,{1,0},
    DXGI_USAGE_RENDER_TARGET_OUTPUT,2,DXGI_SCALING_STRETCH,DXGI_SWAP_EFFECT_FLIP_DISCARD,0,
    DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT};
static D3D12_DESCRIPTOR_HEAP_DESC heap={D3D12_DESCRIPTOR_HEAP_TYPE_RTV,2};
static D3D12_RESOURCE_DESC buffer={D3D12_RESOURCE_DIMENSION_BUFFER,0,4096,1,1,1,0,{1,0},
    D3D12_TEXTURE_LAYOUT_ROW_MAJOR,0};
static D3D12_HEAP_PROPERTIES mem={D3D12_HEAP_TYPE_UPLOAD,0,0,1,1};
static D3D12_TEXTURE_COPY_LOCATION dst,src;
static D3D12_RESOURCE_BARRIER barrier;
static D3D12_VIEWPORT viewport={0,0,8,8,0,1};
static RECT scissor={0,0,4,8};
static D3D12_UNORDERED_ACCESS_VIEW_DESC uav;
static UINT clear[4]={9,9,9,9};
static FLOAT floats[4]={1,1,1,1};
static int submit(void)
{
    ID3D12Fence *fence;
    OK(ID3D12Device_CreateFence(dev,0,0,&IID_ID3D12Fence,RET(fence)));
    for(UINT i=0;i<3;i++){
        ID3D12CommandAllocator *alloc;
        queueDesc.Type=types[i];
        OK(ID3D12Device_CreateCommandQueue(dev,&queueDesc,&IID_ID3D12CommandQueue,RET(queues[i])));
        OK(ID3D12Device_CreateCommandAllocator(dev,types[i],&IID_ID3D12CommandAllocator,RET(alloc)));
        OK(ID3D12Device_CreateCommandList(dev,0,types[i],alloc,NULL,&IID_ID3D12GraphicsCommandList,RET(lists[i])));
        argument.Type=(D3D12_INDIRECT_ARGUMENT_TYPE)i;
        sig.ByteStride=i==0?16:i==1?20:12;
        OK(ID3D12Device_CreateCommandSignature(dev,&sig,NULL,&IID_ID3D12CommandSignature,RET(indirect[i])));
    }
    IDXGIFactory4 *factory;
    IDXGISwapChain1 *base;
    IDXGISwapChain4 *chain;
    OK(CreateDXGIFactory1(&IID_IDXGIFactory4,RET(factory)));
    OK(IDXGIFactory4_CreateSwapChainForHwnd(factory,(IUnknown *)queues[1],(HWND)1,&swap,NULL,NULL,&base));
    OK(IDXGISwapChain1_QueryInterface(base,&IID_IDXGISwapChain4,RET(chain)));
    UINT flags;
    OK(IDXGISwapChain4_CheckColorSpaceSupport(chain,DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709,&flags));
    TEST(flags==1 && IDXGISwapChain4_GetCurrentBackBufferIndex(chain)==0);
    OK(IDXGISwapChain4_SetColorSpace1(chain,DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709));
    OK(IDXGISwapChain4_SetMaximumFrameLatency(chain,2));
    OK(IDXGISwapChain4_GetMaximumFrameLatency(chain,&flags));TEST(flags==2);
    HANDLE ready=IDXGISwapChain4_GetFrameLatencyWaitableObject(chain);
    TEST(ready && WaitForSingleObject(ready,0)==0);
    ID3D12Resource *back,*upload,*output,*readback;
    OK(IDXGISwapChain4_GetBuffer(chain,0,&IID_ID3D12Resource,RET(back)));
    TEST(IDXGISwapChain4_ResizeBuffers(chain,0,16,8,0,swap.Flags)==DXGI_ERROR_INVALID_CALL);
    OK(ID3D12Device_CreateCommittedResource(dev,&mem,0,&buffer,D3D12_RESOURCE_STATE_GENERIC_READ,NULL,
        &IID_ID3D12Resource,RET(upload)));
    mem.Type=D3D12_HEAP_TYPE_READBACK;
    OK(ID3D12Device_CreateCommittedResource(dev,&mem,0,&buffer,D3D12_RESOURCE_STATE_COPY_DEST,NULL,
        &IID_ID3D12Resource,RET(readback)));
    mem.Type=D3D12_HEAP_TYPE_DEFAULT;buffer.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    OK(ID3D12Device_CreateCommittedResource(dev,&mem,0,&buffer,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,NULL,
        &IID_ID3D12Resource,RET(output)));
    UINT *data;
    OK(ID3D12Resource_Map(upload,0,NULL,RET(data)));
    for(UINT y=0;y<8;y++) for(UINT x=0;x<8;x++) data[y*64+x]=0xffff0000;
    data[512]=3;data[513]=1;data[514]=data[515]=0;
    data[516]=data[517]=data[518]=1;data[519]=1;
    data[520]=3;data[521]=1;data[522]=data[523]=data[524]=0;
    data[525]=0x10000;data[526]=2;
    ID3D12Resource_Unmap(upload,0,NULL);
    dst.pResource=back;src.pResource=upload;src.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src.PlacedFootprint.Footprint.Format=swap.Format;
    src.PlacedFootprint.Footprint.Width=src.PlacedFootprint.Footprint.Height=8;
    src.PlacedFootprint.Footprint.Depth=1;src.PlacedFootprint.Footprint.RowPitch=256;
    ID3D12GraphicsCommandList_CopyTextureRegion(lists[0],&dst,0,0,0,&src,NULL);
    ID3D12DescriptorHeap *rt,*cpu,*gpu;
    D3D12_CPU_DESCRIPTOR_HANDLE rtv,h1,h2;
    D3D12_GPU_DESCRIPTOR_HANDLE h3;
    OK(ID3D12Device_CreateDescriptorHeap(dev,&heap,&IID_ID3D12DescriptorHeap,RET(rt)));
    ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(rt,&rtv);
    ID3D12Device_CreateRenderTargetView(dev,back,NULL,rtv);
    ID3D12GraphicsCommandList *l=lists[1];
    barrier.Transition.pResource=back;barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_RENDER_TARGET;
    ID3D12GraphicsCommandList_ResourceBarrier(l,1,&barrier);
    ID3D12GraphicsCommandList_OMSetRenderTargets(l,1,&rtv,0,NULL);
    ID3D12GraphicsCommandList_RSSetViewports(l,1,&viewport);
    ID3D12GraphicsCommandList_RSSetScissorRects(l,1,&scissor);
    ID3D12GraphicsCommandList_OMSetBlendFactor(l,floats);
    ID3D12GraphicsCommandList_OMSetStencilRef(l,1);
    ID3D12GraphicsCommandList_IASetPrimitiveTopology(l,D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D12GraphicsCommandList_SetPipelineState(l,draw);
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(l,root);
    ID3D12GraphicsCommandList_SetPredication(l,upload,3072,D3D12_PREDICATION_OP_NOT_EQUAL_ZERO);
    ID3D12GraphicsCommandList_SetPredication(l,NULL,0,D3D12_PREDICATION_OP_EQUAL_ZERO);
    ID3D12GraphicsCommandList_ExecuteIndirect(l,indirect[0],1,upload,2048,upload,2076);
    D3D12_INDEX_BUFFER_VIEW ib={ID3D12Resource_GetGPUVirtualAddress(upload)+2100,6,DXGI_FORMAT_R16_UINT};
    ID3D12GraphicsCommandList_IASetIndexBuffer(l,&ib);
    ID3D12GraphicsCommandList_ExecuteIndirect(l,indirect[1],1,upload,2080,NULL,0);
    barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_RENDER_TARGET;barrier.Transition.StateAfter=0;
    ID3D12GraphicsCommandList_ResourceBarrier(l,1,&barrier);
    l=lists[2];
    ID3D12GraphicsCommandList_SetPipelineState(l,dispatch);
    ID3D12GraphicsCommandList_SetComputeRootSignature(l,root);
    ID3D12GraphicsCommandList_ExecuteIndirect(l,indirect[2],1,upload,2064,NULL,0);
    heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    OK(ID3D12Device_CreateDescriptorHeap(dev,&heap,&IID_ID3D12DescriptorHeap,RET(cpu)));
    heap.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    OK(ID3D12Device_CreateDescriptorHeap(dev,&heap,&IID_ID3D12DescriptorHeap,RET(gpu)));
    ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(cpu,&h1);
    ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(gpu,&h2);
    ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(gpu,&h3);
    uav.ViewDimension=D3D12_UAV_DIMENSION_BUFFER;uav.Format=DXGI_FORMAT_R32_UINT;uav.Buffer.NumElements=16;
    ID3D12Device_CreateUnorderedAccessView(dev,output,NULL,&uav,h1);
    ID3D12Device_CopyDescriptorsSimple(dev,1,h2,h1,heap.Type);
    ID3D12GraphicsCommandList_SetDescriptorHeaps(l,1,&gpu);
    ID3D12GraphicsCommandList_ClearUnorderedAccessViewUint(l,h3,h1,output,clear,0,NULL);
    UINT stride=ID3D12Device_GetDescriptorHandleIncrementSize(dev,heap.Type);
    h1.ptr+=stride;h2.ptr+=stride;h3.ptr+=stride;
    uav.Format=DXGI_FORMAT_R32_FLOAT;uav.Buffer.FirstElement=16;
    ID3D12Device_CreateUnorderedAccessView(dev,output,NULL,&uav,h1);
    ID3D12Device_CopyDescriptorsSimple(dev,1,h2,h1,heap.Type);
    ID3D12GraphicsCommandList_ClearUnorderedAccessViewFloat(l,h3,h1,output,floats,0,NULL);
    barrier.Transition.pResource=output;barrier.Transition.StateBefore=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    barrier.Transition.StateAfter=D3D12_RESOURCE_STATE_COPY_SOURCE;
    ID3D12GraphicsCommandList_ResourceBarrier(l,1,&barrier);
    ID3D12GraphicsCommandList_CopyBufferRegion(l,readback,0,output,0,128);
    for(UINT i=0;i<3;i++) OK(ID3D12GraphicsCommandList_Close(lists[i]));
    for(UINT i=0;i<3;i++){
        if(i) OK(ID3D12CommandQueue_Wait(queues[i],fence,i));
        ID3D12CommandQueue_ExecuteCommandLists(queues[i],1,(ID3D12CommandList **)&lists[i]);
        OK(ID3D12CommandQueue_Signal(queues[i],fence,i+1));
    }
    OK(ID3D12Fence_SetEventOnCompletion(fence,3,NULL));
    TEST(ID3D12Fence_GetCompletedValue(fence)==3);
    OK(ID3D12Resource_Map(readback,0,NULL,RET(data)));
    TEST(data[0]==9 && data[15]==9 && data[16]==0x3f800000 && data[31]==0x3f800000);ID3D12Resource_Unmap(readback,0,NULL);
    OK(IDXGISwapChain4_Present(chain,0,0));
    TEST(IDXGISwapChain4_GetCurrentBackBufferIndex(chain)==1);
    ID3D12Resource_Release(back);
    OK(IDXGISwapChain4_ResizeBuffers(chain,0,16,8,0,swap.Flags));
    TEST(IDXGISwapChain4_GetCurrentBackBufferIndex(chain)==0);
    UINT nodes[2]={1,1};IUnknown *q[2]={(IUnknown *)queues[1],(IUnknown *)queues[1]};
    OK(IDXGISwapChain4_ResizeBuffers1(chain,2,8,8,0,swap.Flags,nodes,q));
    OK(ID3D12Device_GetDeviceRemovedReason(dev));
    return 0;
}
int entry(Batch *batch)
{
    BYTE *sparse=VirtualAlloc(NULL,3ull<<30,MEM_RESERVE,PAGE_READWRITE);
    TEST(sparse && VirtualAlloc(sparse+(2ull<<30),4096,MEM_COMMIT,PAGE_READWRITE));
    sparse[2ull<<30]=42;
    OK(D3D12CreateDevice(NULL,D3D_FEATURE_LEVEL_11_0,&IID_ID3D12Device,RET(dev)));
    OK(ID3D12Device_QueryInterface(dev,&IID_ID3D12Device2,RET(dev2)));
    const IID *interfaces[]={&IID_ID3D12Device1,&IID_ID3D12Device3,&IID_ID3D12Device4,&IID_ID3D12Device5};
    for(UINT i=0;i<4;i++){
        IUnknown *qi;
        OK(ID3D12Device_QueryInterface(dev,interfaces[i],RET(qi)));
        TEST(qi==(IUnknown *)dev);
        IUnknown_Release(qi);
    }
    int result=features(batch);
    if(result) return result;
    for(UINT v=1;v<=2;v++) if((result=signature(v))!=0) return result;
    for(UINT i=0;i<batch->count;i++) if((result=pipeline(&batch->cases[i],i<2))!=0) return result;
    if(batch->count>2) TEST(retained[0] && retained[1]);
    TEST(sparse[2ull<<30]==42);
    D3D12_PIPELINE_STATE_STREAM_DESC bad={8,&cs};
    ID3D12PipelineState *invalid=draw;
    TEST(ID3D12Device2_CreatePipelineState(dev2,&bad,&IID_ID3D12PipelineState,RET(invalid))==E_INVALIDARG);
    TEST(!invalid);
    bad.SizeInBytes=sizeof cs;cs.cs.tag=D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE;
    TEST(ID3D12Device2_CreatePipelineState(dev2,&bad,&IID_ID3D12PipelineState,RET(invalid))==E_INVALIDARG);
    return submit();
}
