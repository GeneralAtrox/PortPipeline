/* Included by ff_draw.c. One append ring per guest stream. No pointers
 * into guest memory or snapshots are retained after a draw. */

static Stream streams[17];
static ID3DBlob *fixed_code;
static ID3D11VertexShader *fixed_stream;
static struct {
    FFLayout key;
    ID3DBlob *signature;
    ID3D11InputLayout *layout;
} layouts[128];

static void forget_layouts(ID3DBlob *signature)
{
    for (u32 i=0;i<128;++i) if (!signature || layouts[i].signature==signature) {
        FF_DROP(layouts[i].layout);
        layouts[i].signature=NULL;
    }
}

static ID3D11InputLayout *create_layout(const FFLayout *key,ID3DBlob *code,int program)
{
    static const char *const names[]={"POSITION","NORMAL","COLOR","COLOR","TEXCOORD","TEXCOORD"};
    static const UINT indices[]={0,0,0,1,0,1};
    D3D11_INPUT_ELEMENT_DESC desc[16];
    UINT count=program ? 16 : 6;
    for (UINT i=0;i<count;++i) {
        UINT k=key->input[i].slot,rate=k<16 ? key->divisor[k] : 0;
        desc[i]=(D3D11_INPUT_ELEMENT_DESC){program ? "TEXCOORD" : names[i],program ? i : indices[i],
            (DXGI_FORMAT)key->input[i].format,k,key->input[i].offset,
            rate ? D3D11_INPUT_PER_INSTANCE_DATA : D3D11_INPUT_PER_VERTEX_DATA,rate};
    }
    ID3D11InputLayout *next=NULL;
    if (FAILED(ID3D11Device_CreateInputLayout(g_gfx.dev,desc,count,ID3D10Blob_GetBufferPointer(code),
        ID3D10Blob_GetBufferSize(code),&next))) return NULL;
    return next;
}

static ID3D11InputLayout *input_layout(const FFLayout *key,ID3DBlob *code,int program)
{
    const u32 *words=(const u32 *)key;
    u32 hash=(u32)((uintptr_t)code>>4);
    for (u32 j=0;j<sizeof *key/4;++j) hash=(hash^words[j])*16777619u;
    u32 slot=hash>>25;
    if (layouts[slot].signature==code && !memcmp(key,&layouts[slot].key,sizeof *key))
        return layouts[slot].layout;
    ID3D11InputLayout *next=create_layout(key,code,program);
    if (!next) return NULL;
    FF_DROP(layouts[slot].layout);
    layouts[slot].key=*key;
    layouts[slot].signature=code;
    layouts[slot].layout=next;
    return next;
}

static int stream_defaults(void)
{
    static const float defaults[][4]={{0,0,0,1},{1,1,1,1},{0,0,0,0}};
    return streams[16].ptr || upload(streams+16,D3D11_BIND_VERTEX_BUFFER,defaults,sizeof defaults);
}

static int stream_shader(void)
{
    if (!fixed_code) {
        ID3DBlob *code=compile("","vs_stream","vs_5_0");
        if (!code) return 0;
        if (FAILED(ID3D11Device_CreateVertexShader(g_gfx.dev,ID3D10Blob_GetBufferPointer(code),
                ID3D10Blob_GetBufferSize(code),NULL,&fixed_stream))) { FF_DROP(code); return 0; }
        fixed_code=code;
    }
    return 1;
}

/* DX7 has just one interleaved stream. The validated FVF determines all
 * offsets. Missing fields come from a stride-zero stream with the old
 * decoder's defaults, including specular alpha 1 and two zero UV pairs. */
static ID3D11InputLayout *packed[48];

static ID3D11InputLayout *packed_layout(u32 fvf)
{
    u32 slot=((fvf>>8)*16)+((fvf&192)>>4)+((fvf&16)>>3)+((fvf&4)>>2);
    if (packed[slot]) return packed[slot];
    FFLayout key={0};
    u32 pos=fvf&4 ? 16 : 12,offset=0,uv=(fvf>>8)&15;
    const u32 bytes[]={pos,fvf&16 ? 12u : 0u,fvf&64 ? 4u : 0u,fvf&128 ? 4u : 0u,
                       uv ? 8u : 0u,uv==2 ? 8u : 0u};
    const u32 formats[]={pos==16 ? DXGI_FORMAT_R32G32B32A32_FLOAT : DXGI_FORMAT_R32G32B32_FLOAT,
        DXGI_FORMAT_R32G32B32_FLOAT,DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R8G8B8A8_UNORM,
        DXGI_FORMAT_R32G32_FLOAT,DXGI_FORMAT_R32G32_FLOAT};
    for (u32 i=0;i<6;++i) {
        key.input[i].slot=bytes[i] ? 0 : 16;
        key.input[i].offset=bytes[i] ? offset : i==2 ? 16 : 0;
        key.input[i].format=bytes[i] ? formats[i] : DXGI_FORMAT_R32G32B32A32_FLOAT;
        offset+=bytes[i];
    }
    packed[slot]=create_layout(&key,fixed_code,0);
    return packed[slot];
}

static int bind_packed(const FFDraw *d,int change)
{
    UINT stride=d->stride7;
    ID3D11DeviceContext *c=g_gfx.ctx;
    if (change) {
        if (!stream_shader() || !stream_defaults()) return 0;
        ID3D11InputLayout *ia=packed_layout(d->fvf);
        if (!ia) return 0;
        UINT zero=0;
        ID3D11DeviceContext_IASetVertexBuffers(c,16,1,&streams[16].ptr,&zero,&zero);
        ID3D11DeviceContext_IASetInputLayout(c,ia);
        ID3D11DeviceContext_VSSetShader(c,fixed_stream,NULL,0);
    }
    ID3D11DeviceContext_IASetVertexBuffers(c,0,1,&vb.ptr,&stride,&vb.offset);
    return 1;
}

static int bind_geometry(const FFDraw *d)
{
    const FFGeometry *g=d->geometry;
    if (!d->vs && !stream_shader()) return 0;
    ID3D11InputLayout *ia=input_layout(&g->key,d->vs ? d->vs->signature : fixed_code,d->vs!=NULL);
    if (!ia) return 0;
    if (!stream_defaults()) return 0;
    ID3D11Buffer *buffers[17]={0};
    UINT stride[17]={0},offset[17]={0};
    buffers[16]=streams[16].ptr;
    for (u32 k=0;k<16;++k) if (g->data[k]) {
        if (!upload(streams+k,D3D11_BIND_VERTEX_BUFFER,g->data[k],g->bytes[k])) return 0;
        buffers[k]=streams[k].ptr;
        stride[k]=g->key.stride[k];
        offset[k]=streams[k].offset;
    }
    ID3D11DeviceContext_IASetVertexBuffers(g_gfx.ctx,0,17,buffers,stride,offset);
    ID3D11DeviceContext_IASetInputLayout(g_gfx.ctx,ia);
    ID3D11DeviceContext_VSSetShader(g_gfx.ctx,d->vs ? d->vs->vs : fixed_stream,NULL,0);
    return 1;
}

/* Compare the final register image, including state block application,
 * fixed PS overrides, D3DX and rewind. Unchanged banks stay bound. A changed
 * one is rewritten whole: 5 KB costs less than a partial copy's two calls. */
static FFRegisters shadow[2];

static int registers(u32 stage,const FFRegisters *regs)
{
    if (bank[stage].ptr && !memcmp(shadow+stage,regs,sizeof *regs)) return 1;
    if (!upload(bank+stage,D3D11_BIND_CONSTANT_BUFFER,regs,sizeof *regs)) return 0;
    shadow[stage]=*regs;
    return 1;
}

static void geometry_close(void)
{
    for (u32 k=0;k<17;++k) FF_DROP(streams[k].ptr);
    for (u32 i=0;i<48;++i) FF_DROP(packed[i]);
    forget_layouts(NULL);
    FF_DROP(fixed_stream); FF_DROP(fixed_code);
}
