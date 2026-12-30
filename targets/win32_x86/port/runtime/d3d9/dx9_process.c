/* ProcessVertices with SM1/2 and a destination FVF. Run the draw translator's
 * vertex program without rasterization or the D3D11 half-pixel adjustment.
 * Only the packed result crosses back into guest memory. */
#include "dx9.h"
#include "d3d_common/ff_dxbc.h"

typedef struct { float p[4],color[2][4],uv[8][4]; } Result;

ID3D11ComputeShader *n_compile_process(const char *text)
{
    static const char prefix[]=
        "#define PROCESS9 1\n"
#include "w32_ffp.inc"
    ;
    static const char tail[]=
        "\nstruct In9{float4 v[16];};struct Out9{float4 p,d,s,uv[8];};"
        "StructuredBuffer<In9> src9:register(t16); RWStructuredBuffer<Out9> dst9:register(u0);"
        "[numthreads(64,1,1)]void process9(uint i:SV_DispatchThreadID){"
        "uint count,stride;src9.GetDimensions(count,stride);if(i>=count)return;"
        "float4 a;float2 b;Pixel p=program(src9[i].v,a,b);"
        "Out9 o;o.p=p.p;o.d=p.diffuse;o.s=p.specular;"
        "[unroll]for(int j=0;j<8;++j)o.uv[j]=p.coords[j];dst9[i]=o;}";
    size_t n=sizeof prefix+strlen(text)+sizeof tail-1;
    char *source=malloc(n);
    if (!source) return NULL;
    snprintf(source,n,"%s%s%s",prefix,text,tail);
    ID3DBlob *code=NULL,*err=NULL;
    HRESULT hr=ff_compile(source,n-1,"ProcessVertices","process9","cs_5_0",&code,&err);
    free(source);
    if (err) {
        port_log("ProcessVertices: %s\n",(const char *)ID3D10Blob_GetBufferPointer(err));
        FF_DROP(err);
    }
    if (FAILED(hr)) return NULL;
    ID3D11ComputeShader *cs=NULL;
    hr=ID3D11Device_CreateComputeShader(g_gfx.dev,ID3D10Blob_GetBufferPointer(code),
        ID3D10Blob_GetBufferSize(code),NULL,&cs);
    FF_DROP(code);
    return SUCCEEDED(hr) ? cs : NULL;
}

static u32 width(u32 f,u32 i)
{
    return 4*(1+(((f>>(16+2*i))+1)&3));
}

static u32 packed_size(u32 f)
{
    if (((f&14)!=2 && (f&14)!=4) || (f&0xf021) || ((f>>8)&15)>8) return 0;
    u32 n=f&4 ? 16 : 12;
    if (f&16) n+=12;
    if (f&64) n+=4;
    if (f&128) n+=4;
    for (u32 i=0;i<((f>>8)&15);++i) n+=width(f,i);
    return n;
}

static void pack(u8 *dst,u32 f,const Result *out,const FFVertex *v,u32 flags)
{
    const float *p=out->p;
    u32 bytes=f&4 ? 16 : 12;
    const FFState *s=&nine.ff;
    if (p[3]!=0 && (!s->rs[136] || (p[0]>=-p[3] && p[0]<=p[3] && p[1]>=-p[3] &&
        p[1]<=p[3] && p[2]>=0 && p[2]<=p[3]))) {
        float q=1/p[3];
        float screen[]={s->vp[0]+(1+p[0]*q)*s->vp[2]*.5f,s->vp[1]+(1-p[1]*q)*s->vp[3]*.5f,
            s->min_z+(s->max_z-s->min_z)*p[2]*q,q};
        memcpy(dst,screen,bytes);
    } else memcpy(dst,p,bytes);
    dst+=bytes;
    if (f&16) {
        if (!(flags&1)) memcpy(dst,v->n,12);
        dst+=12;
    }
    for (u32 i=0;i<2;++i) if (f&(64u<<i)) {
        for (u32 j=0;j<4;++j) {
            float x=out->color[i][j];
            dst[j==3 ? j : 2-j]=(u8)(!(x>0) ? 0 : x>=1 ? 255 : (int)(255*x+.5f));
        }
        dst+=4;
    }
    for (u32 i=0;i<((f>>8)&15);++i) {
        memcpy(dst,out->uv[i],width(f,i));
        dst+=width(f,i);
    }
}

static int buffer(ID3D11Buffer **out,u32 bind,u32 size,u32 stride,const void *src)
{
    D3D11_BUFFER_DESC d={size,bind ? D3D11_USAGE_DEFAULT : D3D11_USAGE_STAGING,bind,
        bind ? 0 : D3D11_CPU_ACCESS_READ,stride ? D3D11_RESOURCE_MISC_BUFFER_STRUCTURED : 0,stride};
    D3D11_SUBRESOURCE_DATA data={src,0,0};
    return SUCCEEDED(ID3D11Device_CreateBuffer(g_gfx.dev,&d,src ? &data : NULL,out));
}

u32 n_dispatch(const void *inputs,const FFVertex *vertices,u32 count,WObject *dst,u32 index,u32 flags)
{
    u32 stride=packed_size(dst->flags);
    if (!stride || ((u64)index+count)*stride>dst->bytes) return BAD;
    ID3D11ComputeShader *cs=n_compute(n_obj(nine.vs));
    if (!cs) return UNSUP;
    ID3D11DeviceContext *c=g_gfx.ctx;
    ID3D11Buffer *src=NULL,*out=NULL,*staging=NULL,*bank=NULL,*unbound=NULL;
    ID3D11ShaderResourceView *srv=NULL,*empty=NULL;
    ID3D11UnorderedAccessView *uav=NULL,*none=NULL;
    u32 hr=OOM,size=count*(u32)sizeof(Result);
    if (!buffer(&src,D3D11_BIND_SHADER_RESOURCE,count*256,256,inputs) ||
        !buffer(&out,D3D11_BIND_UNORDERED_ACCESS,size,sizeof(Result),NULL) ||
        !buffer(&staging,0,size,0,NULL) ||
        !buffer(&bank,D3D11_BIND_CONSTANT_BUFFER,sizeof(FFRegisters),0,nine.regs) ||
        FAILED(ID3D11Device_CreateShaderResourceView(g_gfx.dev,(ID3D11Resource *)src,NULL,&srv)) ||
        FAILED(ID3D11Device_CreateUnorderedAccessView(g_gfx.dev,(ID3D11Resource *)out,NULL,&uav))) goto done;
    ID3D11DeviceContext_CSSetShader(c,cs,NULL,0);
    ID3D11DeviceContext_CSSetShaderResources(c,16,1,&srv);
    ID3D11DeviceContext_CSSetConstantBuffers(c,1,1,&bank);
    ID3D11DeviceContext_CSSetUnorderedAccessViews(c,0,1,&uav,NULL);
    ID3D11DeviceContext_Dispatch(c,(count+63)/64,1,1);
    ID3D11DeviceContext_CSSetUnorderedAccessViews(c,0,1,&none,NULL);
    ID3D11DeviceContext_CSSetShaderResources(c,16,1,&empty);
    ID3D11DeviceContext_CSSetConstantBuffers(c,1,1,&unbound);
    ID3D11DeviceContext_CSSetShader(c,NULL,NULL,0);
    ID3D11Resource *read=(ID3D11Resource *)staging;
    ID3D11DeviceContext_CopyResource(c,read,(ID3D11Resource *)out);
    D3D11_MAPPED_SUBRESOURCE map;
    if (FAILED(ID3D11DeviceContext_Map(c,read,0,D3D11_MAP_READ,0,&map))) goto done;
    u8 *dest=w_ptr(dst->data+index*stride,count*stride,1);
    for (u32 i=0;i<count;++i) pack(dest+i*stride,dst->flags,(const Result *)map.pData+i,vertices+i,flags);
    ID3D11DeviceContext_Unmap(c,read,0);
    ++dst->d3d9.generation;
    hr=0;
done:
    FF_DROP(uav); FF_DROP(srv); FF_DROP(bank); FF_DROP(staging); FF_DROP(out); FF_DROP(src);
    return hr;
}
