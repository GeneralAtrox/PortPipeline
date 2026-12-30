/* Resolve every nested pointer on a private copy. Guest blobs and PSO
   creation inputs outlive the caller's temporary memory. */
#include "bridge.h"

static u32 blob(Machine *m,ID3DBlob *b,u64 out)
{
    if(!b) return 0;
    Object *o=out?d12_new(m,BYTECODE):NULL;
    if(o){
        o->size=ID3D10Blob_GetBufferSize(b);
        o->data=w_copy(m,ID3D10Blob_GetBufferPointer(b),o->size);
        if(o->data) PUT(out,8,o->va);
        else {d12_drop(m,o->va);o=NULL;}
    }
    DROP(b);return out && !o?OOM:0;
}

u32 d12_serialize(Machine *m,int versioned)
{
    u64 a=A(0),out=A(versioned?1:2),err=A(versioned?2:3);
    if(err) PUT(err,8,0);
    if(!a || !out) return ARG;
    PUT(out,8,0);
    D3D12_VERSIONED_ROOT_SIGNATURE_DESC d={0};
    if(versioned) d=*IN12(D3D12_VERSIONED_ROOT_SIGNATURE_DESC,a);
    else{
        if(U(1)!=D3D_ROOT_SIGNATURE_VERSION_1_0) return ARG;
        d.Version=D3D_ROOT_SIGNATURE_VERSION_1_0;d.Desc_1_0=*IN12(D3D12_ROOT_SIGNATURE_DESC,a);
    }
    D3D12_ROOT_PARAMETER p[64];
    D3D12_ROOT_PARAMETER1 q[64];
    if(d.Version==D3D_ROOT_SIGNATURE_VERSION_1_0){
        D3D12_ROOT_SIGNATURE_DESC *r=&d.Desc_1_0;
        if(r->NumParameters>64 || (r->NumParameters && !r->pParameters)) return ARG;
        if(r->NumParameters) memcpy(p,R((u64)r->pParameters,sizeof(*p)*r->NumParameters),sizeof(*p)*r->NumParameters);
        for(UINT i=0;i<r->NumParameters;i++) if(p[i].ParameterType==D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE){
            D3D12_ROOT_DESCRIPTOR_TABLE *t=&p[i].DescriptorTable;
            t->pDescriptorRanges=ARRAY12(D3D12_DESCRIPTOR_RANGE,t->pDescriptorRanges,t->NumDescriptorRanges);
            if(!t->pDescriptorRanges) return ARG;
        }
        r->pParameters=p;
        r->pStaticSamplers=ARRAY12(D3D12_STATIC_SAMPLER_DESC,r->pStaticSamplers,r->NumStaticSamplers);
        if(r->NumStaticSamplers && !r->pStaticSamplers) return ARG;
    }else if(d.Version==D3D_ROOT_SIGNATURE_VERSION_1_1 || d.Version==D3D_ROOT_SIGNATURE_VERSION_1_2){
        UINT n=d.Desc_1_1.NumParameters;
        if(n>64 || (n && !d.Desc_1_1.pParameters)) return ARG;
        if(n) memcpy(q,R((u64)d.Desc_1_1.pParameters,sizeof(*q)*n),sizeof(*q)*n);
        for(UINT i=0;i<n;i++) if(q[i].ParameterType==D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE){
            D3D12_ROOT_DESCRIPTOR_TABLE1 *t=&q[i].DescriptorTable;
            t->pDescriptorRanges=ARRAY12(D3D12_DESCRIPTOR_RANGE1,t->pDescriptorRanges,t->NumDescriptorRanges);
            if(!t->pDescriptorRanges) return ARG;
        }
        d.Desc_1_1.pParameters=q;
        if(d.Desc_1_1.NumStaticSamplers && !d.Desc_1_1.pStaticSamplers) return ARG;
        if(d.Version==D3D_ROOT_SIGNATURE_VERSION_1_1){
            D3D12_ROOT_SIGNATURE_DESC1 *r=&d.Desc_1_1;
            r->pStaticSamplers=ARRAY12(D3D12_STATIC_SAMPLER_DESC,r->pStaticSamplers,r->NumStaticSamplers);
        }else{
            D3D12_ROOT_SIGNATURE_DESC2 *r=&d.Desc_1_2;
            r->pStaticSamplers=ARRAY12(D3D12_STATIC_SAMPLER_DESC1,r->pStaticSamplers,r->NumStaticSamplers);
        }
    }else return ARG;
    ID3DBlob *code=NULL,*errors=NULL;
    HRESULT hr=versioned?D3D12SerializeVersionedRootSignature(&d,&code,&errors):
                         D3D12SerializeRootSignature(&d.Desc_1_0,d.Version,&code,&errors);
    u32 status=blob(m,code,out);
    blob(m,errors,err);
    return status?status:HR(hr);
}

/* Ordered list of immutable guest spans, walked identically during restore. */
typedef struct Inputs {Machine *m;u64 *next;int save;} Inputs;
static void *span(Inputs *in,const void *a,u64 n)
{
    Machine *m=in->m;
    if(!a || !n) return NULL;
    if(in->save){
        if(n>CAP64-8) return NULL;
        *in->next=w_alloc(m,8+n);
        if(!*in->next) return NULL;
        memcpy(M(*in->next+8,n),R((u64)a,n),n);
    }
    if(!*in->next) return NULL;
    in->next=OUT12(u64,*in->next);
    return in->next+1;
}
void d12_free_pipeline(Machine *m,Object *o)
{
    while(o->data){
        u64 a=o->data;o->data=GET(a,8);w_free(m,a);
    }
}
static const char *semantic(Inputs *in,const char *a)
{
    Machine *m=in->m;
    return span(in,a,in->save?strlen(STR((u64)a))+1:1);
}
static HRESULT shader(Inputs *in,D3D12_SHADER_BYTECODE *s)
{
    s->pShaderBytecode=span(in,s->pShaderBytecode,s->BytecodeLength);
    return s->BytecodeLength && !s->pShaderBytecode?E_INVALIDARG:S_OK;
}
static HRESULT input_layout(Inputs *in,D3D12_INPUT_LAYOUT_DESC *layout,D3D12_INPUT_ELEMENT_DESC *elements)
{
    UINT n=layout->NumElements;
    if(n>32) return E_INVALIDARG;
    if(n){
        void *data=span(in,layout->pInputElementDescs,n*sizeof(*elements));
        if(!data) return E_INVALIDARG;
        memcpy(elements,data,n*sizeof(*elements));
        for(UINT i=0;i<n;i++){
            if(!elements[i].SemanticName) return E_INVALIDARG;
            elements[i].SemanticName=semantic(in,elements[i].SemanticName);
            if(!elements[i].SemanticName) return E_OUTOFMEMORY;
        }
    }
    layout->pInputElementDescs=n?elements:NULL;
    return S_OK;
}

/* Win64 stream entries start on 8-byte boundaries. The payload follows
   the tag at its own natural alignment, not necessarily at byte eight. */
static UINT subobject(UINT type,UINT *offset)
{
#define SUB(tag,T) case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_##tag: *offset=_Alignof(T)>4?8:4;return sizeof(T)
    switch(type){
    SUB(ROOT_SIGNATURE,ID3D12RootSignature *);
    SUB(VS,D3D12_SHADER_BYTECODE);
    SUB(PS,D3D12_SHADER_BYTECODE);
    SUB(DS,D3D12_SHADER_BYTECODE);
    SUB(HS,D3D12_SHADER_BYTECODE);
    SUB(GS,D3D12_SHADER_BYTECODE);
    SUB(CS,D3D12_SHADER_BYTECODE);
    SUB(BLEND,D3D12_BLEND_DESC);
    SUB(SAMPLE_MASK,UINT);
    SUB(RASTERIZER,D3D12_RASTERIZER_DESC);
    SUB(DEPTH_STENCIL,D3D12_DEPTH_STENCIL_DESC);
    SUB(DEPTH_STENCIL1,D3D12_DEPTH_STENCIL_DESC1);
    SUB(INPUT_LAYOUT,D3D12_INPUT_LAYOUT_DESC);
    SUB(IB_STRIP_CUT_VALUE,D3D12_INDEX_BUFFER_STRIP_CUT_VALUE);
    SUB(PRIMITIVE_TOPOLOGY,D3D12_PRIMITIVE_TOPOLOGY_TYPE);
    SUB(RENDER_TARGET_FORMATS,struct D3D12_RT_FORMAT_ARRAY);
    SUB(DEPTH_STENCIL_FORMAT,DXGI_FORMAT);
    SUB(SAMPLE_DESC,DXGI_SAMPLE_DESC);
    SUB(NODE_MASK,UINT);
    SUB(CACHED_PSO,D3D12_CACHED_PIPELINE_STATE);
    SUB(FLAGS,D3D12_PIPELINE_STATE_FLAGS);
    default:return 0;
    }
#undef SUB
}
static HRESULT stream(Machine *m,Object *o,Inputs *in,u8 *buf,void **out)
{
    D3D12_INPUT_ELEMENT_DESC elements[32];
    UINT seen=0;
    for(u64 i=0;i<o->size;){
        UINT type=*(UINT *)(buf+i),off=0;
        UINT size=subobject(type,&off);
        if(!size || size+off>o->size-i || (seen&(1u<<type))) return E_INVALIDARG;
        seen|=1u<<type;
        void *payload=buf+i+off;
        i+=(size+off+7)&~7u;
        if(type==D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE){
            u64 root=*(u64 *)payload;
            if(root && !d12_find(m,root,ROOT)) return E_INVALIDARG;
            if(in->save) o->parent=hold(m,root);
            *(ID3D12RootSignature **)payload=HOST(root,ROOT);
        }else if(type>=D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VS && type<=D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_CS){
            TRY(shader(in,payload));
            if(type==D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_CS && ((D3D12_SHADER_BYTECODE *)payload)->BytecodeLength)
                o->kind=COMPUTE;
        }else if(type==D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_INPUT_LAYOUT){
            TRY(input_layout(in,payload,elements));
        }else if(type==D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_CACHED_PSO){
            D3D12_CACHED_PIPELINE_STATE *cache=payload;
            cache->pCachedBlob=span(in,cache->pCachedBlob,cache->CachedBlobSizeInBytes);
            if(cache->CachedBlobSizeInBytes && !cache->pCachedBlob) return E_INVALIDARG;
        }else if(type==D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS &&
                 ((struct D3D12_RT_FORMAT_ARRAY *)payload)->NumRenderTargets>8) return E_INVALIDARG;
    }
    ID3D12Device2 *dev=NULL;
    TRY(ID3D12Device_QueryInterface(DEV,&IID_ID3D12Device2,(void **)&dev));
    D3D12_PIPELINE_STATE_STREAM_DESC desc={o->size,buf};
    HRESULT hr=ID3D12Device2_CreatePipelineState(dev,&desc,&IID_ID3D12PipelineState,out);
    DROP(dev);return hr;
}
HRESULT d12_pipeline(Machine *m,Object *o,u64 a,void **out)
{
    Inputs in={m,&o->data,!o->data};
    if(o->size){
        void *saved=span(&in,(void *)a,o->size);
        if(!saved) return E_OUTOFMEMORY;
        u8 *buf=malloc(o->size);
        if(!buf) return E_OUTOFMEMORY;
        memcpy(buf,saved,o->size);
        HRESULT hr=stream(m,o,&in,buf,out);
        free(buf);return hr;
    }
    void *src=span(&in,(void *)a,o->kind==COMPUTE?sizeof(D3D12_COMPUTE_PIPELINE_STATE_DESC):
                                               sizeof(D3D12_GRAPHICS_PIPELINE_STATE_DESC));
    if(!src) return E_OUTOFMEMORY;
    u64 root=*(u64 *)src;
    if(root && !d12_find(m,root,ROOT)) return E_INVALIDARG;
    if(in.save) o->parent=hold(m,root);
    if(o->kind==COMPUTE){
        D3D12_COMPUTE_PIPELINE_STATE_DESC d=*(D3D12_COMPUTE_PIPELINE_STATE_DESC *)src;
        d.pRootSignature=HOST(root,ROOT);
        TRY(shader(&in,&d.CS));
        d.CachedPSO.pCachedBlob=span(&in,d.CachedPSO.pCachedBlob,d.CachedPSO.CachedBlobSizeInBytes);
        if(!d.CachedPSO.pCachedBlob) d.CachedPSO.CachedBlobSizeInBytes=0;
        return ID3D12Device_CreateComputePipelineState(DEV,&d,&IID_ID3D12PipelineState,out);
    }
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d=*(D3D12_GRAPHICS_PIPELINE_STATE_DESC *)src;
    d.pRootSignature=HOST(root,ROOT);
    TRY(shader(&in,&d.VS));TRY(shader(&in,&d.PS));TRY(shader(&in,&d.GS));
    TRY(shader(&in,&d.HS));TRY(shader(&in,&d.DS));
    d.CachedPSO.pCachedBlob=span(&in,d.CachedPSO.pCachedBlob,d.CachedPSO.CachedBlobSizeInBytes);
    if(!d.CachedPSO.pCachedBlob) d.CachedPSO.CachedBlobSizeInBytes=0;
    D3D12_INPUT_ELEMENT_DESC elements[32];
    D3D12_SO_DECLARATION_ENTRY decl[128];
    UINT n=d.InputLayout.NumElements,count=d.StreamOutput.NumEntries;
    if(n>32 || count>128 || d.StreamOutput.NumStrides>4) return E_INVALIDARG;
    TRY(input_layout(&in,&d.InputLayout,elements));
    if(count){
        void *data=span(&in,d.StreamOutput.pSODeclaration,count*sizeof(*decl));
        if(!data) return E_INVALIDARG;
        memcpy(decl,data,count*sizeof(*decl));
        for(UINT i=0;i<count;i++) if(decl[i].SemanticName)
            decl[i].SemanticName=semantic(&in,decl[i].SemanticName);
    }
    d.StreamOutput.pSODeclaration=count?decl:NULL;
    d.StreamOutput.pBufferStrides=span(&in,d.StreamOutput.pBufferStrides,4ull*d.StreamOutput.NumStrides);
    if(d.StreamOutput.NumStrides && !d.StreamOutput.pBufferStrides) return E_INVALIDARG;
    return ID3D12Device_CreateGraphicsPipelineState(DEV,&d,&IID_ID3D12PipelineState,out);
}
