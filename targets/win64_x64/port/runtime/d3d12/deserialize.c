/* Store only guest addresses, including the nested descriptor tables.
   Both versions remain valid until the last COM reference is released. */
#include "bridge.h"

static u64 store(Machine *m,Object *o,const void *src,u64 bytes)
{
    if(!bytes || bytes>CAP64-8) return 0;
    u64 p=w_alloc(m,8+bytes);
    if(!p) return 0;
    PUT(p,8,o->data);o->data=p;
    if(src) memcpy(M(p+8,bytes),src,bytes);
    return p+8;
}
static HRESULT copy_desc(Machine *m,Object *o,const D3D12_VERSIONED_ROOT_SIGNATURE_DESC *src)
{
    int old=src->Version==D3D_ROOT_SIGNATURE_VERSION_1_0;
    if(!old && src->Version!=D3D_ROOT_SIGNATURE_VERSION_1_1) return E_NOTIMPL;
    u64 addr=store(m,o,NULL,sizeof(*src));
    if(!addr) return E_OUTOFMEMORY;
    D3D12_VERSIONED_ROOT_SIGNATURE_DESC *dst=OUT12(D3D12_VERSIONED_ROOT_SIGNATURE_DESC,addr);
    dst->Version=src->Version;
    const D3D12_ROOT_SIGNATURE_DESC1 *s=&src->Desc_1_1;
    D3D12_ROOT_SIGNATURE_DESC1 *d=&dst->Desc_1_1;
    /* Both ABIs use the same parameter stride and table layout. */
    _Static_assert(sizeof(D3D12_ROOT_PARAMETER)==sizeof(D3D12_ROOT_PARAMETER1),"parameter stride");
    _Static_assert(sizeof(D3D12_ROOT_SIGNATURE_DESC)==sizeof(D3D12_ROOT_SIGNATURE_DESC1),"signature size");
    d->Flags=s->Flags;d->NumParameters=s->NumParameters;d->NumStaticSamplers=s->NumStaticSamplers;
    if(s->NumStaticSamplers){
        u64 samplers=store(m,o,s->pStaticSamplers,s->NumStaticSamplers*sizeof(*s->pStaticSamplers));
        if(!samplers) return E_OUTOFMEMORY;
        d->pStaticSamplers=(void *)samplers;
    }
    if(s->NumParameters){
        u64 params=store(m,o,NULL,s->NumParameters*sizeof(*s->pParameters));
        if(!params) return E_OUTOFMEMORY;
        d->pParameters=(void *)params;
        for(UINT i=0;i<s->NumParameters;i++){
            const D3D12_ROOT_PARAMETER1 *from=s->pParameters+i;
            D3D12_ROOT_PARAMETER1 *to=OUT12(D3D12_ROOT_PARAMETER1,params+i*sizeof(*to));
            to->ParameterType=from->ParameterType;to->ShaderVisibility=from->ShaderVisibility;
            if(from->ParameterType==D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE){
                UINT count=from->DescriptorTable.NumDescriptorRanges;
                u64 stride=old?sizeof(D3D12_DESCRIPTOR_RANGE):sizeof(D3D12_DESCRIPTOR_RANGE1);
                u64 ranges=store(m,o,from->DescriptorTable.pDescriptorRanges,count*stride);
                if(!ranges) return E_OUTOFMEMORY;
                to->DescriptorTable.NumDescriptorRanges=count;
                to->DescriptorTable.pDescriptorRanges=(void *)ranges;
            }else if(from->ParameterType==D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS)
                to->Constants=from->Constants;
            else{
                to->Descriptor.ShaderRegister=from->Descriptor.ShaderRegister;
                to->Descriptor.RegisterSpace=from->Descriptor.RegisterSpace;
                if(!old) to->Descriptor.Flags=from->Descriptor.Flags;
            }
        }
    }
    o->versions[src->Version-1]=addr;
    return S_OK;
}
u32 d12_deserialize(Machine *m,int versioned)
{
    u64 out=A(3);
    if(!out) return ARG;
    PUT(out,8,0);
    if(!A(0) || !A(1) || !A(2)) return ARG;
    ID3D12VersionedRootSignatureDeserializer *reader=NULL;
    HRESULT hr=D3D12CreateVersionedRootSignatureDeserializer(R(A(0),A(1)),A(1),
        &IID_ID3D12VersionedRootSignatureDeserializer,(void **)&reader);
    if(FAILED(hr)) return HR(hr);
    Object *o=d12_new(m,versioned?DESERIALIZER:LEGACY);
    if(!o){DROP(reader);return OOM;}
    const D3D12_VERSIONED_ROOT_SIGNATURE_DESC *native=reader->lpVtbl->GetUnconvertedRootSignatureDesc(reader);
    o->value=versioned?native->Version:D3D_ROOT_SIGNATURE_VERSION_1_0;
    for(UINT v=1;v<=(versioned?2u:1u);v++){
        const D3D12_VERSIONED_ROOT_SIGNATURE_DESC *desc=NULL;
        hr=reader->lpVtbl->GetRootSignatureDescAtVersion(reader,(D3D_ROOT_SIGNATURE_VERSION)v,&desc);
        if(FAILED(hr)) break;
        hr=copy_desc(m,o,desc);
        if(FAILED(hr)) break;
    }
    DROP(reader);
    if(FAILED(hr) || o->value>2){d12_drop(m,o->va);return FAILED(hr)?HR(hr):UNSUPPORTED;}
    return d12_finish(m,o,A(2),out);
}
u64 d12_description(Machine *m,Object *o,UINT k)
{
    if(o->kind==LEGACY)
        return k==3?o->versions[0]+offsetof(D3D12_VERSIONED_ROOT_SIGNATURE_DESC,Desc_1_0):0;
    if(k==4) return o->versions[o->value-1];
    if(k!=3 || !A(2)) return ARG;
    PUT(A(2),8,0);
    if(U(1)<1 || U(1)>2) return ARG;
    PUT(A(2),8,o->versions[U(1)-1]);return 0;
}
