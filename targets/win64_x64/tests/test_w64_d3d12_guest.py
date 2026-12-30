"""Freestanding guest input for the translated DX12 integration test."""

GUEST = r'''
#define COBJMACROS
#include <d3d12.h>
#include <dxgi1_6.h>
int _fltused;
#define CHECK(x) do {if(FAILED(x)) return __LINE__;} while(0)
#define REQUIRE(x) do {if(!(x)) return __LINE__;} while(0)
#define RET(x) (void **)&(x)
static ID3D12Device *dev;
static ID3D12GraphicsCommandList *list,*repeat;
static ID3D12CommandAllocator *other;
static ID3D12CommandAllocator *alloc;
static ID3D12CommandQueue *queue;
static ID3D12Fence *fence;
static IDXGISwapChain3 *chain;
static ID3D12DescriptorHeap *rt,*ds,*gpu,*cpu;
static ID3D12Resource *resultBuffer,*intermediate,*seedBuffer;
static ID3D12DescriptorHeap *samplers,*heaps[2];
static D3D12_SAMPLER_DESC sampler;
static D3D12_CPU_DESCRIPTOR_HANDLE offscreen;
static D3D12_GPU_DESCRIPTOR_HANDLE second,sampleTable;
static D3D12_CONSTANT_BUFFER_VIEW_DESC cbv;
static D3D12_RESOURCE_BARRIER batch[3];
static ID3D12Resource *back[2],*vb,*ib,*cb,*tex,*depth,*upload,*readback,*output;
static ID3D12Heap *placed;
static ID3D12RootSignature *root,*compute;
static ID3D12PipelineState *pso,*cs;
static D3D12_CPU_DESCRIPTOR_HANDLE rtv,dsv,src,dst;
static D3D12_GPU_DESCRIPTOR_HANDLE table;
static D3D12_GRAPHICS_PIPELINE_STATE_DESC graphics;
static D3D12_COMPUTE_PIPELINE_STATE_DESC dispatch;
static D3D12_VERSIONED_ROOT_SIGNATURE_DESC sig;
static D3D12_ROOT_PARAMETER1 params[4];
static D3D12_ROOT_PARAMETER args[3];
static D3D12_ROOT_SIGNATURE_DESC plain;
static D3D12_DESCRIPTOR_RANGE1 ranges[3];
static D3D12_INPUT_ELEMENT_DESC input={"POSITION",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,0};
static D3D12_COMMAND_QUEUE_DESC direct;
static D3D12_RESOURCE_BARRIER barrier;
static D3D12_VERTEX_BUFFER_VIEW vertices;
static D3D12_INDEX_BUFFER_VIEW indices;
static D3D12_TEXTURE_COPY_LOCATION from,to;
static D3D12_CLEAR_VALUE zclear;
static D3D12_VIEWPORT viewport={0,0,32,24,0,1};
static RECT scissor={0,0,32,24};
static DXGI_SWAP_CHAIN_DESC1 swap={32,24,DXGI_FORMAT_R8G8B8A8_UNORM,FALSE,{1,0},
    DXGI_USAGE_RENDER_TARGET_OUTPUT,2,DXGI_SCALING_STRETCH,DXGI_SWAP_EFFECT_FLIP_DISCARD,0,0};
static const float mesh[]={-1,1,0,0, 1,1,1,0, -1,-1,0,1, 1,-1,1,1};
static const WORD ix[]={0,1,2,2,1,3};
static const float magenta[]={1,0,1,1};
static D3D12_RANGE empty;
static HANDLE event;
static UINT *mapped;
static int shaders(D3D12_SHADER_BYTECODE *code)
{
    ID3DBlob *blob;
    ranges[0].RangeType=D3D12_DESCRIPTOR_RANGE_TYPE_SRV;ranges[0].NumDescriptors=1;
    ranges[1].RangeType=D3D12_DESCRIPTOR_RANGE_TYPE_CBV;ranges[1].NumDescriptors=1;
    ranges[1].BaseShaderRegister=2;ranges[1].OffsetInDescriptorsFromTableStart=1;
    ranges[2].RangeType=D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;ranges[2].NumDescriptors=1;
    params[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[0].DescriptorTable.NumDescriptorRanges=2;params[0].DescriptorTable.pDescriptorRanges=ranges;
    params[3].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[3].DescriptorTable.NumDescriptorRanges=1;params[3].DescriptorTable.pDescriptorRanges=ranges+2;
    params[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;
    params[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[2].Constants.ShaderRegister=1;params[2].Constants.Num32BitValues=1;
    sig.Version=D3D_ROOT_SIGNATURE_VERSION_1_1;
    sig.Desc_1_1.NumParameters=4;sig.Desc_1_1.pParameters=params;
    sig.Desc_1_1.Flags=D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    CHECK(D3D12SerializeVersionedRootSignature(&sig,&blob,NULL));
    CHECK(ID3D12Device_CreateRootSignature(dev,0,ID3D10Blob_GetBufferPointer(blob),
        ID3D10Blob_GetBufferSize(blob),&IID_ID3D12RootSignature,RET(root)));
    ID3D10Blob_Release(blob);
    graphics.pRootSignature=root;graphics.VS=code[0];graphics.PS=code[1];
    graphics.InputLayout.NumElements=1;graphics.InputLayout.pInputElementDescs=&input;
    graphics.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    graphics.SampleMask=~0u;graphics.SampleDesc.Count=1;
    graphics.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;
    graphics.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
    graphics.RasterizerState.DepthClipEnable=TRUE;
    graphics.BlendState.RenderTarget[0].RenderTargetWriteMask=15;
    graphics.DepthStencilState.DepthEnable=TRUE;
    graphics.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ALL;
    graphics.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_LESS;
    graphics.NumRenderTargets=1;graphics.RTVFormats[0]=swap.Format;graphics.DSVFormat=DXGI_FORMAT_D32_FLOAT;
    CHECK(ID3D12Device_CreateGraphicsPipelineState(dev,&graphics,&IID_ID3D12PipelineState,RET(pso)));
    args[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_UAV;
    args[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;
    args[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    args[2].Constants.Num32BitValues=2;
    plain.pParameters=args;plain.NumParameters=3;
    CHECK(D3D12SerializeRootSignature(&plain,D3D_ROOT_SIGNATURE_VERSION_1,&blob,NULL));
    CHECK(ID3D12Device_CreateRootSignature(dev,0,ID3D10Blob_GetBufferPointer(blob),
        ID3D10Blob_GetBufferSize(blob),&IID_ID3D12RootSignature,RET(compute)));
    ID3D10Blob_Release(blob);
    dispatch.pRootSignature=compute;dispatch.CS=code[2];
    CHECK(ID3D12Device_CreateComputePipelineState(dev,&dispatch,&IID_ID3D12PipelineState,RET(cs)));
    return 0;
}
static D3D12_HEAP_PROPERTIES mem={D3D12_HEAP_TYPE_UPLOAD,0,0,1,1};
static D3D12_RESOURCE_DESC desc={D3D12_RESOURCE_DIMENSION_BUFFER,0,512,1,1,1,0,
    {1,0},D3D12_TEXTURE_LAYOUT_ROW_MAJOR,0};
static D3D12_HEAP_DESC heap;
static D3D12_RESOURCE_ALLOCATION_INFO info;
static D3D12_DESCRIPTOR_HEAP_DESC hd;
#define MAKE(p,s,clear) CHECK(ID3D12Device_CreateCommittedResource(dev,&mem,0,&desc,s,clear,&IID_ID3D12Resource,RET(p)))
#define HEAP(p) CHECK(ID3D12Device_CreateDescriptorHeap(dev,&hd,&IID_ID3D12DescriptorHeap,RET(p)))
static int resources(void)
{
    void *p;
    MAKE(vb,D3D12_RESOURCE_STATE_GENERIC_READ,NULL);
    MAKE(ib,D3D12_RESOURCE_STATE_GENERIC_READ,NULL);
    desc.Width=64ull<<20;
    MAKE(cb,D3D12_RESOURCE_STATE_GENERIC_READ,NULL);
    desc.Width=512;
    MAKE(upload,D3D12_RESOURCE_STATE_GENERIC_READ,NULL);
    CHECK(ID3D12Resource_Map(vb,0,&empty,&p));
    for(UINT i=0;i<16;i++) ((float *)p)[i+4]=mesh[i];
    D3D12_RANGE written={16,80};
    ID3D12Resource_Unmap(vb,0,&written);
    CHECK(ID3D12Resource_Map(ib,0,&empty,&p));
    for(UINT i=0;i<6;i++) ((WORD *)p)[i]=ix[i];
    ID3D12Resource_Unmap(ib,0,NULL);
    CHECK(ID3D12Resource_Map(cb,0,&empty,RET(mapped)));
    REQUIRE((UINT64)mapped>=0x40000000000ull && (UINT64)mapped<0x40100000000ull);
    mapped[0]=1;mapped[64]=42;
    CHECK(ID3D12Resource_Map(upload,0,&empty,&p));
    ((UINT *)p)[0]=0xff0000ff;((UINT *)p)[1]=0xff00ff00;
    ((UINT *)p)[4]=2;((UINT *)p)[64]=0xffff0000;((UINT *)p)[65]=0xffffffff;
    ID3D12Resource_Unmap(upload,0,NULL);
    vertices.BufferLocation=ID3D12Resource_GetGPUVirtualAddress(vb)+16;
    vertices.SizeInBytes=64;vertices.StrideInBytes=16;
    indices.BufferLocation=ID3D12Resource_GetGPUVirtualAddress(ib);
    indices.SizeInBytes=12;indices.Format=DXGI_FORMAT_R16_UINT;
    REQUIRE((vertices.BufferLocation>>56)==3);
    mem.Type=D3D12_HEAP_TYPE_READBACK;
    MAKE(readback,D3D12_RESOURCE_STATE_COPY_DEST,NULL);
    MAKE(resultBuffer,D3D12_RESOURCE_STATE_COPY_DEST,NULL);
    mem.Type=D3D12_HEAP_TYPE_DEFAULT;
    MAKE(seedBuffer,D3D12_RESOURCE_STATE_COPY_DEST,NULL);
    desc.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    ID3D12Device_GetResourceAllocationInfo(dev,&info,0,1,&desc);
    heap.SizeInBytes=info.SizeInBytes;heap.Properties=mem;heap.Flags=D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS;
    CHECK(ID3D12Device_CreateHeap(dev,&heap,&IID_ID3D12Heap,RET(placed)));
    CHECK(ID3D12Device_CreatePlacedResource(dev,placed,0,&desc,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
        NULL,&IID_ID3D12Resource,RET(output)));
    desc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;desc.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN;
    desc.Flags=0;desc.Format=swap.Format;desc.Width=desc.Height=2;
    MAKE(tex,D3D12_RESOURCE_STATE_COPY_DEST,NULL);
    from.pResource=upload;from.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    UINT rows=0;UINT64 stride=0,total=0;
    ID3D12Device_GetCopyableFootprints(dev,&desc,0,1,0,&from.PlacedFootprint,&rows,&stride,&total);
    REQUIRE(from.PlacedFootprint.Footprint.RowPitch==256 && rows==2 && stride==8 && total>=264);
    to.pResource=tex;
    desc.Flags=D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;desc.Format=DXGI_FORMAT_D32_FLOAT;
    desc.Width=32;desc.Height=24;zclear.Format=desc.Format;zclear.DepthStencil.Depth=1;
    MAKE(depth,D3D12_RESOURCE_STATE_DEPTH_WRITE,&zclear);
    desc.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;desc.Format=swap.Format;
    MAKE(intermediate,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,NULL);
    hd.NumDescriptors=5;hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;HEAP(rt);
    hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_DSV;HEAP(ds);
    hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;HEAP(cpu);
    hd.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;HEAP(gpu);
    hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;HEAP(samplers);
    D3D12_CPU_DESCRIPTOR_HANDLE sh;
    ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(samplers,&sh);
    ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(samplers,&sampleTable);
    sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.ComparisonFunc=D3D12_COMPARISON_FUNC_ALWAYS;sampler.MaxAnisotropy=1;
    ID3D12Device_CreateSampler(dev,&sampler,sh);
    heaps[0]=samplers;heaps[1]=gpu;
    ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(rt,&rtv);
    ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(ds,&dsv);
    ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(cpu,&src);
    ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(gpu,&dst);
    ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(gpu,&table);
    REQUIRE((table.ptr>>56)==2 && (dst.ptr>>56)==1);
    for(UINT i=0;i<2;i++){
        CHECK(IDXGISwapChain3_GetBuffer(chain,i,&IID_ID3D12Resource,RET(back[i])));
        D3D12_CPU_DESCRIPTOR_HANDLE h=rtv;
        h.ptr+=i*ID3D12Device_GetDescriptorHandleIncrementSize(dev,D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        ID3D12Device_CreateRenderTargetView(dev,back[i],NULL,h);
    }
    offscreen=rtv;
    offscreen.ptr+=2*ID3D12Device_GetDescriptorHandleIncrementSize(dev,D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    ID3D12Device_CreateRenderTargetView(dev,intermediate,NULL,offscreen);
    ID3D12Device_CreateDepthStencilView(dev,depth,NULL,dsv);
    ID3D12Device_CreateShaderResourceView(dev,tex,NULL,src);
    UINT step=ID3D12Device_GetDescriptorHandleIncrementSize(dev,D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    table.ptr+=step;dst.ptr+=step;
    ID3D12Device_CopyDescriptors(dev,1,&dst,NULL,1,&src,NULL,D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    ID3D12Device_CopyDescriptorsSimple(dev,1,dst,src,D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    cbv.BufferLocation=ID3D12Resource_GetGPUVirtualAddress(cb)+256;cbv.SizeInBytes=256;
    dst.ptr+=step;ID3D12Device_CreateConstantBufferView(dev,&cbv,dst);
    second.ptr=table.ptr+2*step;
    dst.ptr+=step;ID3D12Device_CreateShaderResourceView(dev,intermediate,NULL,dst);
    dst.ptr+=step;ID3D12Device_CreateConstantBufferView(dev,&cbv,dst);
    ID3D12GraphicsCommandList_CopyResource(repeat,resultBuffer,output);
    CHECK(ID3D12GraphicsCommandList_Close(repeat));
    return 0;
}
static void transition(ID3D12Resource *p,D3D12_RESOURCE_STATES a,D3D12_RESOURCE_STATES b)
{
    barrier.Transition.pResource=p;barrier.Transition.StateBefore=a;barrier.Transition.StateAfter=b;
    ID3D12GraphicsCommandList_ResourceBarrier(list,1,&barrier);
}
static int scene(UINT frame)
{
    UINT i=IDXGISwapChain3_GetCurrentBackBufferIndex(chain);
    REQUIRE(i==frame%2);
    if(frame){
        CHECK(ID3D12CommandAllocator_Reset(alloc));
        CHECK(ID3D12GraphicsCommandList_Reset(list,alloc,NULL));
    }else{
        ID3D12GraphicsCommandList_CopyTextureRegion(list,&to,0,0,0,&from,NULL);
        transition(tex,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        ID3D12GraphicsCommandList_CopyBufferRegion(list,seedBuffer,0,upload,16,4);
        transition(seedBuffer,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }
    if(frame) transition(output,D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    ID3D12GraphicsCommandList_SetPipelineState(list,cs);
    ID3D12GraphicsCommandList_SetComputeRootSignature(list,compute);
    ID3D12GraphicsCommandList_SetComputeRootUnorderedAccessView(list,0,ID3D12Resource_GetGPUVirtualAddress(output));
    ID3D12GraphicsCommandList_SetComputeRootShaderResourceView(list,1,ID3D12Resource_GetGPUVirtualAddress(seedBuffer));
    UINT constants[2];constants[0]=100+frame;constants[1]=0;
    ID3D12GraphicsCommandList_SetComputeRoot32BitConstants(list,2,2,constants,0);
    ID3D12GraphicsCommandList_SetComputeRoot32BitConstant(list,2,21,1);
    ID3D12GraphicsCommandList_Dispatch(list,4,1,1);
    batch[0].Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;batch[0].UAV.pResource=output;
    batch[1].Transition.pResource=output;
    batch[1].Transition.StateBefore=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    batch[1].Transition.StateAfter=D3D12_RESOURCE_STATE_COPY_SOURCE;
    batch[2].Type=D3D12_RESOURCE_BARRIER_TYPE_ALIASING;
    ID3D12GraphicsCommandList_ResourceBarrier(list,3,batch);
    ID3D12GraphicsCommandList_CopyBufferRegion(list,readback,0,output,0,16);
    transition(intermediate,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
    D3D12_CPU_DESCRIPTOR_HANDLE h=rtv;
    h.ptr+=i*ID3D12Device_GetDescriptorHandleIncrementSize(dev,D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    ID3D12GraphicsCommandList_OMSetRenderTargets(list,1,&offscreen,TRUE,&dsv);
    ID3D12GraphicsCommandList_ClearRenderTargetView(list,offscreen,magenta,0,NULL);
    ID3D12GraphicsCommandList_ClearDepthStencilView(list,dsv,D3D12_CLEAR_FLAG_DEPTH,1,0,0,NULL);
    ID3D12GraphicsCommandList_SetPipelineState(list,pso);
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(list,root);
    ID3D12GraphicsCommandList_SetDescriptorHeaps(list,2,heaps);
    ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(list,3,sampleTable);
    ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(list,0,table);
    ID3D12GraphicsCommandList_SetGraphicsRootConstantBufferView(list,1,ID3D12Resource_GetGPUVirtualAddress(cb));
    ID3D12GraphicsCommandList_IASetPrimitiveTopology(list,D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D12GraphicsCommandList_IASetVertexBuffers(list,0,1,&vertices);
    ID3D12GraphicsCommandList_IASetIndexBuffer(list,&indices);
    ID3D12GraphicsCommandList_RSSetViewports(list,1,&viewport);
    ID3D12GraphicsCommandList_RSSetScissorRects(list,1,&scissor);
    UINT first=0;
    ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(list,2,1,&first,0);
    ID3D12GraphicsCommandList_DrawIndexedInstanced(list,6,1,0,0,0);
    ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstant(list,2,1,0);
    ID3D12GraphicsCommandList_DrawIndexedInstanced(list,6,1,0,0,0);
    transition(intermediate,D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    transition(back[i],0,D3D12_RESOURCE_STATE_RENDER_TARGET);
    ID3D12GraphicsCommandList_OMSetRenderTargets(list,1,&h,FALSE,&dsv);
    ID3D12GraphicsCommandList_ClearDepthStencilView(list,dsv,D3D12_CLEAR_FLAG_DEPTH,1,0,0,NULL);
    ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(list,0,second);
    ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstant(list,2,0,0);
    ID3D12GraphicsCommandList_DrawIndexedInstanced(list,6,1,0,0,0);
    transition(back[i],D3D12_RESOURCE_STATE_RENDER_TARGET,0);
    CHECK(ID3D12GraphicsCommandList_Close(list));
    ID3D12CommandQueue_ExecuteCommandLists(queue,1,(ID3D12CommandList **)&list);
    ID3D12CommandQueue_ExecuteCommandLists(queue,1,(ID3D12CommandList **)&repeat);
    if(!frame) CHECK(ID3D12Fence_SetEventOnCompletion(fence,1,event));
    CHECK(ID3D12CommandQueue_Signal(queue,fence,frame+1));
    if(frame) CHECK(ID3D12Fence_SetEventOnCompletion(fence,frame+1,event));
    REQUIRE(WaitForSingleObject(event,1000)==0 && WaitForSingleObject(event,0)==WAIT_TIMEOUT);
    REQUIRE(ID3D12Fence_GetCompletedValue(fence)==frame+1);
    CHECK(ID3D12CommandQueue_Wait(queue,fence,frame+1));
    UINT *values;
    CHECK(ID3D12Resource_Map(readback,0,NULL,RET(values)));
    for(UINT j=0;j<4;j++) REQUIRE(values[j]==123+frame+j);
    ID3D12Resource_Unmap(readback,0,&empty);
    CHECK(ID3D12Resource_Map(resultBuffer,0,NULL,RET(values)));
    for(UINT j=0;j<4;j++) REQUIRE(values[j]==123+frame+j);
    ID3D12Resource_Unmap(resultBuffer,0,&empty);
    if(!frame) ID3D12Resource_Release(upload);
    if(!frame) CHECK(IDXGISwapChain3_Present(chain,0,0));
    else {static DXGI_PRESENT_PARAMETERS pp;CHECK(IDXGISwapChain3_Present1(chain,0,0,&pp));}
    return 0;
}
int entry(D3D12_SHADER_BYTECODE *code)
{
    IDXGIFactory4 *factory;
    IDXGIAdapter *adapter;
    IDXGISwapChain1 *swap1;
    ID3D12Device5 *alias;
    CHECK(CreateDXGIFactory1(&IID_IDXGIFactory4,RET(factory)));
    CHECK(IDXGIFactory4_EnumWarpAdapter(factory,&IID_IDXGIAdapter,RET(adapter)));
    IDXGIFactory6 *factory6;
    IDXGIAdapter1 *chosen;
    DXGI_ADAPTER_DESC1 details;
    CHECK(IDXGIFactory4_QueryInterface(factory,&IID_IDXGIFactory6,RET(factory6)));
    CHECK(IDXGIFactory6_EnumAdapterByGpuPreference(factory6,0,DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
        &IID_IDXGIAdapter1,RET(chosen)));
    CHECK(IDXGIAdapter1_GetDesc1(chosen,&details));
    IDXGIAdapter1_Release(chosen);
    CHECK(IDXGIFactory4_EnumAdapterByLuid(factory,details.AdapterLuid,&IID_IDXGIAdapter1,RET(chosen)));
    REQUIRE((void *)chosen==(void *)adapter);
    IDXGIAdapter1_Release(chosen);
    REQUIRE(IDXGIFactory6_EnumAdapters1(factory6,1,&chosen)==DXGI_ERROR_NOT_FOUND && !chosen);
    BOOL tearing=TRUE;
    CHECK(IDXGIFactory6_CheckFeatureSupport(factory6,DXGI_FEATURE_PRESENT_ALLOW_TEARING,&tearing,sizeof tearing));
    REQUIRE(!tearing);
    IDXGIFactory6_Release(factory6);
    CHECK(D3D12CreateDevice((IUnknown *)adapter,D3D_FEATURE_LEVEL_11_0,&IID_ID3D12Device,RET(dev)));
    CHECK(ID3D12Device_QueryInterface(dev,&IID_ID3D12Device5,RET(alias)));
    ID3D12Device5_Release(alias);
    D3D12_FEATURE_DATA_ROOT_SIGNATURE rs={D3D_ROOT_SIGNATURE_VERSION_1_1};
    CHECK(ID3D12Device_CheckFeatureSupport(dev,D3D12_FEATURE_ROOT_SIGNATURE,&rs,sizeof rs));
    CHECK(ID3D12Device_CreateCommandQueue(dev,&direct,&IID_ID3D12CommandQueue,RET(queue)));
    CHECK(IDXGIFactory4_CreateSwapChainForHwnd(factory,(IUnknown *)queue,(HWND)1,&swap,NULL,NULL,&swap1));
    CHECK(IDXGISwapChain1_QueryInterface(swap1,&IID_IDXGISwapChain3,RET(chain)));
    CHECK(ID3D12Device_CreateCommandAllocator(dev,0,&IID_ID3D12CommandAllocator,RET(alloc)));
    CHECK(ID3D12Device_CreateCommandList(dev,0,0,alloc,NULL,&IID_ID3D12GraphicsCommandList,RET(list)));
    CHECK(ID3D12Device_CreateCommandAllocator(dev,0,&IID_ID3D12CommandAllocator,RET(other)));
    CHECK(ID3D12Device_CreateCommandList(dev,0,0,other,NULL,&IID_ID3D12GraphicsCommandList,RET(repeat)));
    CHECK(ID3D12Device_CreateFence(dev,0,0,&IID_ID3D12Fence,RET(fence)));
    event=CreateEventW(NULL,FALSE,FALSE,NULL);
    REQUIRE(event);
    CHECK(ID3D12Fence_SetEventOnCompletion(fence,7,event));
    CHECK(ID3D12Fence_Signal(fence,7));
    REQUIRE(WaitForSingleObject(event,0)==0);
    CHECK(ID3D12Fence_Signal(fence,0));
    int result=shaders(code);
    if(result) return result;
    result=resources();
    if(result) return result;
    for(UINT i=0;i<3;i++){
        if(i==2) for(UINT k=0;k<64;k++) mapped[k]=k;
        result=scene(i);
        if(result) return result;
    }
    ID3D12Resource_Release(back[0]);ID3D12Resource_Release(back[1]);
    CHECK(IDXGISwapChain3_ResizeBuffers(chain,2,16,8,0,0));
    CHECK(ID3D12Device_GetDeviceRemovedReason(dev));
    return 0;
}
'''
