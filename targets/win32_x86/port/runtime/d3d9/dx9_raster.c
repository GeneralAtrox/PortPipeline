/* F6-only second colour attachment. A StretchRect into the visible surface
 * moves the winning draw IDs using the same pixel-centre mapping as colour.
 * One quad that textures the finished scene over the whole screen does the
 * same. A quad that redraws an untouched copy of the visible surface, to add a
 * glow for example, leaves the IDs beneath it. Any other textured composite is
 * a visible draw with its own ID. */
#include "dx9.h"
#include "d3d_common/ff_dxbc.h"

typedef struct {
    ID3D11RenderTargetView *rtv;
    ID3D11ShaderResourceView *srv;
    u32 id;
} Tags;
static Tags tags[W_OBJECTS];
static int tagged;
/* The visible surface counts its changes. A copy holds the count it was made at. */
static u32 strokes=1,mirrors[W_OBJECTS];
static ID3D11Buffer *constants;
static ID3D11VertexShader *quad;
static FFProgram transfer,scene;
static u32 coordinate;
typedef struct { float bounds[4],tag[4],planes[6][4]; } Raster;
static Raster previous;

void n_tags_drop(WObject *o)
{
    Tags *t=tags+(o-w_objects);
    FF_DROP(t->rtv); FF_DROP(t->srv); t->id=0;
}

void n_tags_clear(WObject *o)
{
    Tags *t=tags+(o-w_objects);
    float clear[4]={0};
    if (o->va==nine.back) ++strokes;
    mirrors[o-w_objects]=0;
    if (t->rtv) ID3D11DeviceContext_ClearRenderTargetView(g_gfx.ctx,t->rtv,clear);
}

void n_tags_end(void)
{
    if (tagged) for (u32 i=0;i<W_OBJECTS;++i) n_tags_drop(w_objects+i);
    tagged=0;
}

void n_tags_close(void)
{
    n_tags_end();
    FF_DROP(constants); FF_DROP(quad); ff_forget(&transfer); ff_forget(&scene);
}

static int attach(WObject *o,u32 w,u32 h)
{
    Tags *t=tags+(o-w_objects);
    if (!t->rtv) {
        D3D11_TEXTURE2D_DESC d={w,h,1,1,DXGI_FORMAT_R8G8B8A8_UNORM,{1,0},
            D3D11_USAGE_DEFAULT,D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE,0,0};
        ID3D11Texture2D *image=NULL;
        HRESULT hr=ID3D11Device_CreateTexture2D(g_gfx.dev,&d,NULL,&image);
        if (SUCCEEDED(hr)) hr=ID3D11Device_CreateRenderTargetView(g_gfx.dev,(ID3D11Resource *)image,NULL,&t->rtv);
        if (SUCCEEDED(hr)) hr=ID3D11Device_CreateShaderResourceView(g_gfx.dev,(ID3D11Resource *)image,NULL,&t->srv);
        FF_DROP(image);
        if (FAILED(hr)) { n_tags_drop(o); return 0; }
        tagged=1;
        n_tags_clear(o);
    } else if (o->va==nine.back) n_tags_clear(o);
    ID3D11RenderTargetView *rt[2]={NULL,t->rtv};
    ID3D11DepthStencilView *depth=NULL;
    ID3D11DeviceContext_OMGetRenderTargets(g_gfx.ctx,1,rt,&depth);
    ID3D11DeviceContext_OMSetRenderTargets(g_gfx.ctx,2,rt,depth);
    FF_DROP(rt[0]); FF_DROP(depth);
    return 1;
}

static int bind(const Raster *data)
{
    if (!constants) {
        D3D11_BUFFER_DESC d={sizeof(Raster),D3D11_USAGE_DEFAULT,D3D11_BIND_CONSTANT_BUFFER,0,0,0};
        D3D11_SUBRESOURCE_DATA init={data,0,0};
        if (FAILED(ID3D11Device_CreateBuffer(g_gfx.dev,&d,&init,&constants))) return 0;
    } else if (memcmp(data,&previous,sizeof previous))
        ID3D11DeviceContext_UpdateSubresource(g_gfx.ctx,(ID3D11Resource *)constants,0,NULL,data,0,0);
    previous=*data;
    ID3D11DeviceContext_PSSetConstantBuffers(g_gfx.ctx,2,1,&constants);
    ID3D11DeviceContext_VSSetConstantBuffers(g_gfx.ctx,2,1,&constants);
    return 1;
}

static int quad_of(const FFDraw *d,float low[2],float high[2])
{
    u32 n=d->indices ? d->indices : d->count,step=sizeof *d->vertices,count=d->count;
    const u8 *p=(const u8 *)d->vertices;
    const FFGeometry *g=d->geometry;
    if (n!=(d->prim==4 ? 6u : 4u) || (g && (d->vs || g->key.input[0].slot>=16))) return 0;
    if (g) {
        u32 k=g->key.input[0].slot;
        step=g->key.stride[k];
        p=(const u8 *)g->data[k]+g->key.input[0].offset;
        count=step ? g->bytes[k]/step : 0;
    }
    low[0]=low[1]=1e9f; high[0]=high[1]=-1e9f;
    for (u32 i=0;i<count;++i) for (u32 j=0;j<2;++j) {
        float v;
        memcpy(&v,p+i*step+4*j,4);
        if (low[j]>v) low[j]=v;
        if (high[j]<v) high[j]=v;
    }
    return 1;
}

static int covers(const FFDraw *d)
{
    float low[2],high[2];
    return (d->fvf&4) && quad_of(d,low,high) && low[0]<=1 && low[1]<=1 &&
        high[0]>=(float)d->width-1 && high[1]>=(float)d->height-1;
}

void n_tags_mirror(WObject *src,WObject *dst,const u32 *r,const u32 *q)
{
    int whole=!r[0] && !r[1] && r[2]==src->d3d9.w && r[3]==src->d3d9.h && !q[0] && !q[1] &&
        q[2]==dst->d3d9.w && q[3]==dst->d3d9.h;
    mirrors[dst-w_objects]=whole ? strokes : 0;
}

/* A post-effect quad reaches a vertex shader already in clip space. */
int n_tags_through(const FFDraw *draw,u32 sampled)
{
    float low[2],high[2];
    if (draw->offscreen) return 0;
    int full=draw->vs ? !(draw->fvf&4) && quad_of(draw,low,high) && low[0]<=-.99f && low[1]<=-.99f &&
        high[0]>=.99f && high[1]>=.99f : covers(draw);
    if (full) for (u32 k=0;k<8;++k) if (sampled>>k&1 && nine.tex[k])
        for (u32 i=0;i<w_object_count;++i)
            if (mirrors[i]==strokes && w_objects[i].d3d9.parent==nine.tex[k]) return 1;
    ++strokes;
    return 0;
}

void n_scene_tags(FFDraw *draw,u32 sampled)
{
    static const char text[]=N_RASTER
        "Texture2D<float4> ids:register(t16);"
        "[earlydepthstencil] void program(Pixel px){uint2 dst=(uint2)px.p.xy;"
        "if(any(px.p.xy<scissor9.xy)||any(px.p.xy>=scissor9.zw))return;"
        "float2 size;ids.GetDimensions(size.x,size.y);"
        "float4 v=ids.Load(int3((int2)floor(px.coords[(uint)tag9.x].xy*size),0));"
        "uint id=uint(v.r*255+.5)+256*uint(v.g*255+.5);"
        "if(!id){scrub_pick_write(px.p,1);return;}"
        "u_opaque[dst]=id|(255u<<16)|(uint(v.b*255+.5)<<24);"
        "u_count[dst]=0;u_opaque_prev[dst]=0;u_depth[uint3(dst,0)]=v.b;}";
    static FFProgram copy;
    if (draw->offscreen || !covers(draw)) return;
    for (u32 k=0;k<8;++k) if (sampled>>k&1 && nine.tex[k]) for (u32 i=0;i<w_object_count;++i) {
        if (!tags[i].id || w_objects[i].d3d9.parent!=nine.tex[k]) continue;
        if (!scene.pick && !ff_program(&scene,text,0,1)) return;
        ID3D11DeviceContext_PSSetShaderResources(g_gfx.ctx,16,1,&tags[i].srv);
        coordinate=nine.ps ? k : nine.ff.stage[k][11]&7;
        copy=*draw->ps; copy.pick=scene.pick; draw->ps=&copy;
        return;
    }
}

int n_raster(const FFState *s,const FFDraw *draw,u32 id)
{
    u32 w=draw->offscreen ? draw->width : g_gfx.draw_w,h=draw->offscreen ? draw->height : g_gfx.draw_h;
    Raster data={.bounds={0,0,(float)w,(float)h}};
    if (s->rs[174]) for (u32 i=0;i<4;++i) {
        float scale=i&1 ? (float)h/draw->height : (float)w/draw->width;
        data.bounds[i]=scale*(s32)nine.scissor[i];
    }
    if (s->rs[136] && !(draw->fvf&4)) for (u32 i=0;i<6;++i)
        if (s->rs[152]&(1u<<i)) memcpy(data.planes[i],nine.planes[i],16);
    data.tag[0]=(float)coordinate;
    if (id) {
        if (!attach(n_obj(nine.target),w,h)) return 0;
        tags[n_obj(nine.target)-w_objects].id=id;
        mirrors[n_obj(nine.target)-w_objects]=0;
        data.tag[0]=(id&255)/255.f; data.tag[1]=(id>>8)/255.f; data.tag[3]=1;
    }
    return bind(&data);
}

static int shaders(void)
{
    static const char vs[]=
        "float4 main(uint i:SV_VertexID):SV_Position{"
        "return float4(float2((i<<1)&2,i&2)*float2(2,-2)+float2(-1,1),0,1);}";
    static const char ps[]=N_RASTER
        "Texture2D<float4> ids:register(t16);"
        "void program(float4 p:SV_Position){uint2 dst=(uint2)p.xy;"
        "int2 src=(int2)floor(scissor9.xy+(p.xy-tag9.xy)*scissor9.zw);"
        "float4 v=ids.Load(int3(src,0));uint id=uint(v.r*255+.5)+256*uint(v.g*255+.5);"
        "if(!id&&tag9.z>0)return;"
        "u_opaque[dst]=id|(255u<<16)|(uint(v.b*255+.5)<<24);"
        "u_count[dst]=0;u_opaque_prev[dst]=0;u_depth[uint3(dst,0)]=v.b;}";
    if (!quad) {
        ID3DBlob *code=NULL;
        if (FAILED(ff_compile(vs,sizeof vs-1,"copy","main","vs_4_0",&code,NULL))) return 0;
        HRESULT hr=ID3D11Device_CreateVertexShader(g_gfx.dev,ID3D10Blob_GetBufferPointer(code),
            ID3D10Blob_GetBufferSize(code),NULL,&quad);
        FF_DROP(code);
        if (FAILED(hr)) return 0;
    }
    return transfer.pick || ff_program(&transfer,ps,0,1);
}

void n_blit_tags(WObject *src,const u32 *r,const u32 *q,int overlay)
{
    Tags *t=tags+(src-w_objects);
    ID3D11DeviceContext *c=g_gfx.ctx;
    ++strokes;
    ID3D11DeviceContext_OMSetRenderTargets(c,0,NULL,NULL);
    float sx=(float)g_gfx.draw_w/nine.params[0],sy=(float)g_gfx.draw_h/nine.params[1];
    D3D11_VIEWPORT v={q[0]*sx,q[1]*sy,(q[2]-q[0])*sx,(q[3]-q[1])*sy,0,1};
    Raster data={.bounds={(float)r[0],(float)r[1],(r[2]-r[0])/v.Width,(r[3]-r[1])/v.Height},
        .tag={v.TopLeftX,v.TopLeftY,(float)overlay,0}};
    if (overlay) data.bounds[2]=data.bounds[3]=1;
    if (!shaders() || !bind(&data)) { scrub_pick_fail("D3D9 blit program"); return; }
    /* A missing ID surface means this frame only cleared or uploaded it. */
    ScrubDrawInfo copy={.pass_type=SCRUB_POST,.guest_pc=w_thread->site};
    strcpy_s(copy.geo,sizeof copy.geo,"StretchRect");
    u32 id=t->id ? t->id : scrub_pick_add_draw(&copy);
    if (!id || !scrub_pick_begin_draw(id,transfer.pick)) { scrub_pick_fail("D3D9 blit IDs"); return; }
    ID3D11DeviceContext_RSSetState(c,NULL);
    ID3D11DeviceContext_RSSetViewports(c,1,&v);
    ID3D11DeviceContext_IASetInputLayout(c,NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(c,D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(c,quad,NULL,0);
    ID3D11DeviceContext_PSSetShaderResources(c,16,1,&t->srv);
    ID3D11DeviceContext_Draw(c,3,0);
    ID3D11ShaderResourceView *empty=NULL;
    ID3D11DeviceContext_PSSetShaderResources(c,16,1,&empty);
    scrub_pick_end_draw();
}
