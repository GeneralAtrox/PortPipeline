/* Exercise the guest device vtable with bytecode and reflected input records.
   Only test data enters the arena. No DLL or game code is loaded. */
#include <d3d11shader.h>

static u64 create_object(Machine *m,UINT slot,UINT kind,u64 a,u64 b,u64 d,u64 e)
{
    X64Cpu *c=&m->cpu;
    u64 out=m->d.scratch+128;
    c->rcx=dx_state(m)->single[DEVICE];
    assert(c->rcx);
    c->rip=GET(GET(c->rcx,8)+8*slot,8);
    c->rdx=a;c->r8=b;c->r9=d;
    PUT(c->rsp+40,8,slot==11?e:out);
    PUT(c->rsp+48,8,out);
    u64 hr=w_d3d11(m,"@dispatch");
    if(hr) fprintf(stderr,"device slot %u failed %llx\n",slot,hr);
    assert(!hr && HOST(GET(out,8),kind));
    return GET(out,8);
}

static UINT input_layout(Machine *m,ID3D11ShaderReflection *r,UINT count,u64 va,u64 length)
{
    static const DXGI_FORMAT formats[3][4]={
        {DXGI_FORMAT_R32_UINT,DXGI_FORMAT_R32G32_UINT,DXGI_FORMAT_R32G32B32_UINT,DXGI_FORMAT_R32G32B32A32_UINT},
        {DXGI_FORMAT_R32_SINT,DXGI_FORMAT_R32G32_SINT,DXGI_FORMAT_R32G32B32_SINT,DXGI_FORMAT_R32G32B32A32_SINT},
        {DXGI_FORMAT_R32_FLOAT,DXGI_FORMAT_R32G32_FLOAT,DXGI_FORMAT_R32G32B32_FLOAT,DXGI_FORMAT_R32G32B32A32_FLOAT}
    };
    D3D11_INPUT_ELEMENT_DESC elements[32]={0};
    UINT n=0;
    for(UINT j=0;j<count;j++){
        D3D11_SIGNATURE_PARAMETER_DESC p;
        assert(SUCCEEDED(r->lpVtbl->GetInputParameterDesc(r,j,&p)));
        if(p.SystemValueType!=D3D_NAME_UNDEFINED) continue;
        UINT width=0;
        for(UINT mask=p.Mask;mask;mask>>=1) width+=mask&1;
        assert(n<32 && width && width<=4 && p.ComponentType>=1 && p.ComponentType<=3);
        elements[n].SemanticName=(LPCSTR)w_copy(m,p.SemanticName,strlen(p.SemanticName)+1);
        elements[n].SemanticIndex=p.SemanticIndex;
        elements[n].Format=formats[p.ComponentType-1][width-1];
        elements[n++].AlignedByteOffset=D3D11_APPEND_ALIGNED_ELEMENT;
    }
    if(!n) return 0;
    u64 src=w_copy(m,elements,n*sizeof *elements);
    u64 obj=create_object(m,11,LAYOUT,src,n,va,length);
    for(UINT j=0;j<n;j++) w_free(m,(u64)elements[j].SemanticName);
    w_free(m,src);
    assert(!dx_drop(m,obj));
    return 1;
}

static void shader_corpus(Machine *m)
{
    X64Cpu saved=m->cpu;
    m->cpu.rsp-=128;
    FILE *stream=fopen("shaders.bin","rb");
    UINT record[2],counts[6]={0},layouts=0,shipped=0;
    assert(stream);
    while(fread(record,sizeof record,1,stream)==1){
        UINT type=record[0],n=record[1];
        if(!n) break;
        void *bytes=malloc(n);
        assert(bytes && fread(bytes,n,1,stream)==1);
        ID3DBlob *code=NULL,*errors=NULL;
        if(type){
            HRESULT hr=D3DCompile(bytes,n,NULL,NULL,NULL,"main",type==1?"vs_5_0":"ps_5_0",
                                  0,0,&code,&errors);
            if(FAILED(hr) && errors) fprintf(stderr,"%s\n",(char *)ID3D10Blob_GetBufferPointer(errors));
            DROP(errors);
            assert(SUCCEEDED(hr));
        }else shipped++;
        void *data=code?ID3D10Blob_GetBufferPointer(code):bytes;
        SIZE_T length=code?ID3D10Blob_GetBufferSize(code):n;
        ID3D11ShaderReflection *r=NULL;
        assert(SUCCEEDED(D3DReflect(data,length,&IID_ID3D11ShaderReflection,(void **)&r)));
        D3D11_SHADER_DESC desc;
        assert(SUCCEEDED(r->lpVtbl->GetDesc(r,&desc)));
        UINT stage=D3D11_SHVER_GET_TYPE(desc.Version);
        assert(stage==0 || stage==1 || stage==5);
        counts[stage]++;
        u64 va=w_copy(m,data,length);
        u64 obj=create_object(m,stage==0?15:stage==1?12:18,stage==0?PS:stage==1?VS:CS,va,length,0,0);
        if(stage==1) layouts+=input_layout(m,r,desc.InputParameters,va,length);
        assert(!dx_drop(m,obj));
        w_free(m,va);
        r->lpVtbl->Release(r);
        DROP(code);
        free(bytes);
    }
    assert(!feof(stream) && !ferror(stream));
    fclose(stream);
    printf("shipped=%u VS=%u PS=%u CS=%u layouts=%u\n",shipped,counts[1],counts[0],counts[5],layouts);
    m->cpu=saved;
}
