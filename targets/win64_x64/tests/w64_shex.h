/* Construct a compatible space-zero signature. Validate guest bytecode
   translation and WARP PSO creation without dispatching any game code. */
static void shex(Machine *m,UINT count)
{
    D3D12_DESCRIPTOR_RANGE ranges[]={
        {D3D12_DESCRIPTOR_RANGE_TYPE_CBV,14,0,0,0},
        {D3D12_DESCRIPTOR_RANGE_TYPE_SRV,128,0,0,14},
        {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER,16,0,0,0}};
    D3D12_ROOT_PARAMETER params[2]={0};
    for(UINT i=0;i<2;i++){
        params[i].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[i].DescriptorTable.NumDescriptorRanges=i?1:2;
        params[i].DescriptorTable.pDescriptorRanges=ranges+2*i;
    }
    D3D12_ROOT_SIGNATURE_DESC desc={2,params,0,NULL,
        D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
    ID3DBlob *code=NULL;
    assert(SUCCEEDED(D3D12SerializeRootSignature(&desc,D3D_ROOT_SIGNATURE_VERSION_1,&code,NULL)));
    Object *root=d12_new(m,ROOT);
    assert(root);
    root->size=ID3D10Blob_GetBufferSize(code);
    root->data=w_copy(m,ID3D10Blob_GetBufferPointer(code),root->size);
    DROP(code);
    assert(SUCCEEDED(d12_build(m,root)));
    u64 iid=w_copy(m,&IID_ID3D12PipelineState,16),out=w_alloc(m,8);
    FILE *f=fopen("shex.bin","rb");
    assert(f);
    for(UINT j=0;j<count;j++){
        UINT header[3];
        assert(fread(header,4,3,f)==3 && header[2]<=32);
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d={0};
        d.pRootSignature=(ID3D12RootSignature *)root->va;
        for(UINT stage=0;stage<2;stage++){
            UINT n=header[stage];
            u64 a=w_alloc(m,n);
            assert(a && fread(M(a,n),1,n,f)==n);
            D3D12_SHADER_BYTECODE *b=stage?&d.PS:&d.VS;
            b->pShaderBytecode=(void *)a;b->BytecodeLength=n;
        }
        D3D12_INPUT_ELEMENT_DESC elements[32]={0};
        for(UINT i=0;i<header[2];i++){
            char text[16];
            UINT kind=0;
            assert(fread(text,1,16,f)==16 && fread(&elements[i].SemanticIndex,4,1,f)==1 &&
                   fread(&kind,4,1,f)==1);
            elements[i].SemanticName=(char *)w_copy(m,text,sizeof text);
            elements[i].Format=kind==1?DXGI_FORMAT_R32G32B32A32_UINT:DXGI_FORMAT_R32G32B32A32_FLOAT;
            elements[i].AlignedByteOffset=i*16;
        }
        d.InputLayout.NumElements=header[2];
        d.InputLayout.pInputElementDescs=(void *)w_copy(m,elements,sizeof elements);
        d.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.SampleMask=~0u;d.SampleDesc.Count=1;
        d.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;
        d.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
        d.BlendState.RenderTarget[0].RenderTargetWriteMask=15;
        d.NumRenderTargets=1;d.RTVFormats[0]=DXGI_FORMAT_R8G8B8A8_UNORM;
        u64 addr=w_copy(m,&d,sizeof d);
        u64 hr=w_call(m,DX12PROC+8*10,state(m)->one[DEVICE],addr,iid,out);
        if(hr) fprintf(stderr,"SHEX pair %u HRESULT %08x\n",j,(UINT)hr);
        assert(!hr && d12_find(m,GET(out,8),GRAPHICS));
        d12_drop(m,GET(out,8));
        for(UINT i=0;i<header[2];i++) w_free(m,(u64)elements[i].SemanticName);
        w_free(m,(u64)d.InputLayout.pInputElementDescs);
        w_free(m,(u64)d.VS.pShaderBytecode);w_free(m,(u64)d.PS.pShaderBytecode);w_free(m,addr);
    }
    assert(fgetc(f)==EOF);
    fclose(f);d12_drop(m,root->va);w_free(m,iid);w_free(m,out);
    printf("SHEX 194 PS + 100 VS, %u graphics PSOs\n",count);
}
