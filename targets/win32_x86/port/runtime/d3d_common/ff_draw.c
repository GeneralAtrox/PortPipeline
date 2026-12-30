/* Bind guest streams or the canonical converted layout. Append geometry
 * to dynamic buffers, discarding only on wrap. */
#include "ffp.h"
#include "ff_dxbc.h"
#include <string.h>

static const char source[]=
#include "w32_ffp.inc"
    "\nPixel vs_stream(float4 pos:POSITION,float3 n:NORMAL,float4 d:COLOR0,"
    "float4 s:COLOR1,float2 a:TEXCOORD0,float2 b:TEXCOORD1){"
    "Vertex v={pos,n,d,s,float4(a,b)};return vs_main(v);}\n"
;
typedef struct { float pos[4],dir[4],color[4],ambient[4],att[4]; } Light;
typedef struct {
    float matrix[4][16],vp[4],range[4],diffuse[4],ambient[4],emit[4],scene[4],fog_color[4],factor[4];
    u32 mode[4],alpha[4],fog[4],color_op[2][4],alpha_op[2][4];
    Light lights[8];
} Constants;
typedef struct { ID3D11Buffer *ptr; u32 capacity,offset,end; } Stream;
static Stream vb,ib,cb,bank[2];
static ID3D11VertexShader *vs;
static ID3D11PixelShader *ps,*pick;
static ID3D11InputLayout *layout;
/* Only adjacent packed DX7 draws share bindings. A blit, pick, frame
 * boundary, D3D9 draw, restore or failed submission invalidates them. */
static int bound;
static u32 last_fvf,last_prim,last_mode;
static ID3D11ShaderResourceView *last_views[2];

/* Only complete fixed-function triangle lists are independent of draw
 * boundaries. Keep their order and the original vertex bytes. The first
 * draw binds both ring offsets. Further draws only append, never discard
 * or retain guest pointers. The pick pass always keeps one ID per draw. */
static u32 batch_vertices,batch_indices;

void ff_flush(void)
{
    if (batch_indices) ID3D11DeviceContext_DrawIndexed(g_gfx.ctx,batch_indices,0,0);
    batch_indices=batch_vertices=0;
    ib.end=(ib.end+3u)&~3u;
}

void ff_unbind(void)
{
    ff_flush();
    if (bound) {
        ID3D11ShaderResourceView *empty[2]={0};
        ID3D11DeviceContext_PSSetShaderResources(g_gfx.ctx,0,2,empty);
        bound=0;
    }
}

static ID3DBlob *compile(const char *prefix,const char *entry,const char *profile)
{
    ID3DBlob *blob=NULL,*errors=NULL;
    size_t n=strlen(prefix);
    char *code=malloc(n+sizeof source);
    if (!code) return NULL;
    memcpy(code,prefix,n); memcpy(code+n,source,sizeof source);
    HRESULT hr=ff_compile(code,n+sizeof source-1,"ffp",entry,profile,&blob,&errors);
    if (errors) {
        port_log("fixed function: %s\n",(const char *)ID3D10Blob_GetBufferPointer(errors));
        FF_DROP(errors);
    }
    free(code);
    return FAILED(hr) ? NULL : blob;
}

static int pixel(ID3D11PixelShader **shader,const char *prefix)
{
    ID3DBlob *code=compile(prefix,"ps_main","ps_5_0");
    if (!code) return 0;
    HRESULT hr=ID3D11Device_CreatePixelShader(g_gfx.dev,ID3D10Blob_GetBufferPointer(code),
        ID3D10Blob_GetBufferSize(code),NULL,shader);
    FF_DROP(code);
    return SUCCEEDED(hr);
}

static int shaders(void)
{
    const D3D11_INPUT_ELEMENT_DESC elements[]={
        {"POSITION",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,0,0},
        {"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,16,0,0},
        {"COLOR",0,DXGI_FORMAT_R8G8B8A8_UNORM,0,28,0,0},
        {"COLOR",1,DXGI_FORMAT_R8G8B8A8_UNORM,0,32,0,0},
        {"TEXCOORD",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,36,0,0}
    };
    ID3DBlob *code=compile("","vs_main","vs_5_0");
    if (!code) return 0;
    void *bytes=ID3D10Blob_GetBufferPointer(code);
    size_t size=ID3D10Blob_GetBufferSize(code);
    int ok=SUCCEEDED(ID3D11Device_CreateVertexShader(g_gfx.dev,bytes,size,NULL,&vs)) &&
        SUCCEEDED(ID3D11Device_CreateInputLayout(g_gfx.dev,elements,5,bytes,size,&layout));
    FF_DROP(code);
    if (ok && pixel(&ps,"")) return 1;
    FF_DROP(vs); FF_DROP(layout);
    return 0;
}

static void forget_layouts(ID3DBlob *signature);

void ff_forget(FFProgram *p)
{
    if (p->signature) { forget_layouts(p->signature); FF_DROP(p->signature); }
    FF_DROP(p->vs); FF_DROP(p->layout); FF_DROP(p->ps); FF_DROP(p->pick);
}

int ff_program(FFProgram *p,const char *text,int vertex,int picking)
{
    const char *prefix=picking ? scrub_pick_prelude() : "";
    size_t n=strlen(prefix)+sizeof source+strlen(text);
    char *hlsl=malloc(n);
    if (!hlsl) return 0;
    snprintf(hlsl,n,"%s%s%s",prefix,source,text);
    ID3DBlob *blob=NULL,*err=NULL;
    HRESULT hr=ff_compile(hlsl,n-1,"legacy","program",
        picking ? "ps_5_0" : vertex ? "vs_4_0" : "ps_4_0",&blob,&err);
    free(hlsl);
    if (err) {
        port_log("legacy: %s\n",(const char *)ID3D10Blob_GetBufferPointer(err));
        FF_DROP(err);
    }
    if (FAILED(hr)) return 0;
    void *data=ID3D10Blob_GetBufferPointer(blob);
    size_t bytes=ID3D10Blob_GetBufferSize(blob);
    if (vertex) {
        D3D11_INPUT_ELEMENT_DESC desc[16];
        for (u32 i=0;i<16;++i)
            desc[i]=(D3D11_INPUT_ELEMENT_DESC){"TEXCOORD",i,DXGI_FORMAT_R32G32B32A32_FLOAT,0,16*i,0,0};
        hr=ID3D11Device_CreateInputLayout(g_gfx.dev,desc,16,data,bytes,&p->layout);
        if (SUCCEEDED(hr)) hr=ID3D11Device_CreateVertexShader(g_gfx.dev,data,bytes,NULL,&p->vs);
        if (FAILED(hr)) FF_DROP(p->layout);
        else { p->signature=blob; blob=NULL; }
    } else hr=ID3D11Device_CreatePixelShader(g_gfx.dev,data,bytes,NULL,picking ? &p->pick : &p->ps);
    FF_DROP(blob);
    return SUCCEEDED(hr);
}

static int append(Stream *stream,u32 bind,const void *data,u32 bytes,const FFDraw *list)
{
    int geometry=bind!=D3D11_BIND_CONSTANT_BUFFER;
    if (!stream->ptr || stream->capacity<bytes) {
        FF_DROP(stream->ptr);
        u32 capacity=geometry ? 1048576u : bytes;
        while (capacity<bytes && capacity<0x40000000u) capacity*=2;
        if (capacity<bytes) capacity=bytes;
        D3D11_BUFFER_DESC d={capacity,D3D11_USAGE_DYNAMIC,bind,D3D11_CPU_ACCESS_WRITE,0,0};
        if (FAILED(ID3D11Device_CreateBuffer(g_gfx.dev,&d,NULL,&stream->ptr))) return 0;
        stream->capacity=capacity;
        stream->end=0;
    }
    u32 offset=geometry && stream->end<=stream->capacity-bytes ? stream->end : 0;
    D3D11_MAP mode=offset ? D3D11_MAP_WRITE_NO_OVERWRITE : D3D11_MAP_WRITE_DISCARD;
    D3D11_MAPPED_SUBRESOURCE m;
    ID3D11Resource *res=(ID3D11Resource *)stream->ptr;
    if (FAILED(ID3D11DeviceContext_Map(g_gfx.ctx,res,0,mode,0,&m))) return 0;
    u8 *dest=(u8 *)m.pData+offset;
    if (list && list->fan7) {
        u16 *out=(u16 *)dest;
        const u16 *index=data;
        for (u32 j=1;j<list->fan7-1;++j) {
            *out++=index ? index[0] : 0;
            *out++=index ? index[j] : (u16)j;
            *out++=index ? index[j+1] : (u16)(j+1);
        }
    } else if (list) {
        u16 *out=(u16 *)dest;
        if (list->indices) {
            int bias=(int)batch_vertices+list->base_vertex;
            if (!bias) memcpy(out,list->index,bytes);
            else for (u32 i=0;i<list->indices;++i) out[i]=(u16)(list->index[i]+bias);
        } else {
            for (u32 i=0;i<list->count;++i) out[i]=(u16)(batch_vertices+i);
        }
    } else memcpy(dest,data,bytes);
    ID3D11DeviceContext_Unmap(g_gfx.ctx,res,0);
    stream->offset=offset;
    stream->end=list && !list->fan7 ? offset+bytes : (offset+bytes+3u)&~3u;
    return 1;
}

static int upload(Stream *stream,u32 bind,const void *data,u32 bytes)
{
    return append(stream,bind,data,bytes,NULL);
}

#include "ff_geometry.h"

static void unpack(float v[4],u32 argb)
{
    v[0]=((argb>>16)&255)/255.f; v[1]=((argb>>8)&255)/255.f;
    v[2]=(argb&255)/255.f; v[3]=(argb>>24)/255.f;
}

static int constants(const FFState *s,const FFDraw *d)
{
    Constants b={0};
    const u32 *r=s->rs;
    memcpy(b.matrix,s->matrix,sizeof s->matrix);
    static Constants last;
    if (cb.ptr && !memcmp(last.matrix[0],s->matrix[0],64)) memcpy(b.matrix[3],last.matrix[3],64);
    else ff_normal_matrix(s->matrix[0],b.matrix[3]);
    for (int i=0;i<4;++i) b.vp[i]=(float)s->vp[i];
    b.range[0]=s->min_z; b.range[1]=s->max_z;
    memcpy(b.range+2,r+36,8);
    memcpy(b.diffuse,s->material,16);
    memcpy(b.ambient,s->material+4,16);
    memcpy(b.emit,s->material+12,16);
    unpack(b.scene,r[139]); unpack(b.fog_color,r[34]); unpack(b.factor,r[60]);
    b.mode[0]=d->fvf&4; b.mode[1]=r[137]; b.mode[2]=r[141] && (d->fvf&64);
    b.alpha[0]=r[15]; b.alpha[1]=r[25]; b.alpha[2]=r[24]&255;
    b.fog[0]=r[28]; b.fog[1]=r[35] ? r[35] : r[140]; b.fog[2]=r[48]; b.fog[3]=r[38];
    for (int k=0;k<2;++k) {
        const u32 *t=s->stage[k];
        memcpy(b.color_op[k],t+1,12); memcpy(b.alpha_op[k],t+4,12);
        b.color_op[k][3]=t[11]&1;
        if (!d->texture[k] && (t[2]&15)==2 && t[1]!=3) b.color_op[k][0]=1;
    }
    for (int k=0;k<8;++k) if (s->enabled[k]) {
        const FFLight *l=s->lights+k;
        Light *out=b.lights+k;
        memcpy(out->pos,l->position,12); out->pos[3]=(float)l->type;
        memcpy(out->dir,l->direction,12); out->dir[3]=l->range;
        memcpy(out->color,l->diffuse,16); memcpy(out->ambient,l->ambient,16);
        memcpy(out->att,l->attenuation,12);
    }
    if (cb.ptr && !memcmp(&last,&b,sizeof b)) return 1;
    if (!upload(&cb,D3D11_BIND_CONSTANT_BUFFER,&b,sizeof b)) return 0;
    last=b;
    return 1;
}

static void issue(const FFDraw *d)
{
    if (d->indices && d->instances>1)
        ID3D11DeviceContext_DrawIndexedInstanced(g_gfx.ctx,d->indices,d->instances,0,d->base_vertex,0);
    else if (d->indices) ID3D11DeviceContext_DrawIndexed(g_gfx.ctx,d->indices,0,d->base_vertex);
    else ID3D11DeviceContext_Draw(g_gfx.ctx,d->count,0);
}

static int draw(const FFState *s,const FFDraw *d)
{
    if (!vs && !shaders()) return 0;
    if (!d->stride7 || g_scrub_pick_active) ff_unbind();
    u32 dirty=bound ? d->dirty7 : FF_ALL;
    u32 mode=(d->fvf&68u)|(d->texture[0]!=NULL)|((d->texture[1]!=NULL)<<1);
    UINT stride=d->stride7 ? d->stride7 : d->vs ? 256 : sizeof(FFVertex);
    u32 step=d->index_bytes==4 ? 4 : 2;
    const void *data=d->stride7 || d->vs ? d->inputs : d->vertices;
    ID3D11DeviceContext *c=g_gfx.ctx;
    ID3D11ShaderResourceView *views[8]={0};
    for (int k=0;k<8;++k) if (d->texture[k]) views[k]=d->texture[k]->srv;
    u32 n=d->indices ? d->indices : d->count;
    int list=d->stride7 && !g_scrub_pick_active && d->prim==4 && !d->fan7 &&
        n%3==0 && d->count<=65535;
    u32 bytes=d->count*stride;
    if (batch_indices && (!list || dirty || last_fvf!=d->fvf || memcmp(last_views,views,sizeof last_views) ||
        batch_vertices+d->count>65535 || bytes>vb.capacity-vb.end || n*2>ib.capacity-ib.end)) ff_flush();
    if ((!d->geometry && !upload(&vb,D3D11_BIND_VERTEX_BUFFER,data,bytes)) ||
        ((d->indices || list) && !append(&ib,D3D11_BIND_INDEX_BUFFER,d->index,n*step,
                                       list || d->fan7 ? d : NULL))) return 0;
    if (batch_indices) {
        batch_indices+=n;
        batch_vertices+=d->count;
        return 1;
    }
    if ((((dirty&FF_CONSTANTS) || mode!=last_mode) && !constants(s,d)) ||
        (dirty && !ff_bind(s,dirty))) return 0;
    if (d->stride7) {
        if (!bind_packed(d,!bound || last_fvf!=d->fvf)) return 0;
        if (!bound || memcmp(last_views,views,sizeof last_views)) {
            ID3D11DeviceContext_PSSetShaderResources(c,0,2,views);
            memcpy(last_views,views,sizeof last_views);
        }
    } else ID3D11DeviceContext_PSSetShaderResources(c,0,8,views);
    if (d->vs) {
        if (!registers(0,d->regs)) return 0;
        ID3D11DeviceContext_VSSetConstantBuffers(c,1,1,&bank[0].ptr);
    }
    if (d->ps) {
        if (!registers(1,d->regs+1)) return 0;
        ID3D11DeviceContext_PSSetConstantBuffers(c,1,1,&bank[1].ptr);
    }
    if (!bound) {
        ID3D11DeviceContext_VSSetConstantBuffers(c,0,1,&cb.ptr);
        ID3D11DeviceContext_PSSetConstantBuffers(c,0,1,&cb.ptr);

        ID3D11DeviceContext_PSSetShader(c,d->ps ? d->ps->ps : ps,NULL,0);
        if (!d->geometry && !d->stride7) {
            ID3D11DeviceContext_VSSetShader(c,d->vs ? d->vs->vs : vs,NULL,0);
            ID3D11DeviceContext_IASetInputLayout(c,d->vs ? d->vs->layout : layout);
        }
    }
    if (d->geometry) {
        if (!bind_geometry(d)) return 0;
    } else if (!d->stride7) ID3D11DeviceContext_IASetVertexBuffers(c,0,1,&vb.ptr,&stride,&vb.offset);
    if (!bound || last_prim!=d->prim) ID3D11DeviceContext_IASetPrimitiveTopology(c,(D3D11_PRIMITIVE_TOPOLOGY)d->prim);
    if (d->indices || list) ID3D11DeviceContext_IASetIndexBuffer(c,ib.ptr,step==4 ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT,ib.offset);
    D3D11_VIEWPORT v={0};
    if (dirty&FF_VIEWPORT) {
        float sx=(float)g_gfx.draw_w/(float)d->width,sy=(float)g_gfx.draw_h/(float)d->height;
        if (d->offscreen) sx=sy=1;
        v=(D3D11_VIEWPORT){sx*s->vp[0],sy*s->vp[1],sx*s->vp[2],sy*s->vp[3],s->min_z,s->max_z};
        D3D11_RECT sc={(LONG)v.TopLeftX,(LONG)v.TopLeftY,(LONG)(v.TopLeftX+v.Width),(LONG)(v.TopLeftY+v.Height)};
        ID3D11DeviceContext_RSSetViewports(c,1,&v);
        ID3D11DeviceContext_RSSetScissorRects(c,1,&sc);
    }
    if (g_scrub_pick_active && d->offscreen) scrub_pick_fail("offscreen draw provenance");
    else if (g_scrub_pick_active) {
        u32 id=ff_pick(s,d,&v);
        ID3D11PixelShader *companion=d->ps ? d->ps->pick : pick;
        if (!d->ps && !pick && pixel(&pick,scrub_pick_prelude())) companion=pick;
        if (!id || !companion || !scrub_pick_begin_draw(id,companion))
            scrub_pick_fail("fixed-function companion draw");
        else { issue(d); scrub_pick_end_draw(); }
    }
    if (list) { batch_vertices=d->count; batch_indices=n; }
    else issue(d);
    if (d->stride7 && !g_scrub_pick_active) {
        bound=1; last_fvf=d->fvf; last_prim=d->prim; last_mode=mode;
    } else {
        memset(views,0,sizeof views);
        ID3D11DeviceContext_PSSetShaderResources(c,0,8,views);
    }
    return 1;
}

int ff_draw(const FFState *s,const FFDraw *d)
{
    int ok=draw(s,d);
    if (!ok) ff_unbind();
    return ok;
}

void ff_close(void)
{
    ff_unbind();
    geometry_close();
    FF_DROP(bank[0].ptr); FF_DROP(bank[1].ptr);
    FF_DROP(vb.ptr); FF_DROP(ib.ptr); FF_DROP(cb.ptr);
    FF_DROP(layout); FF_DROP(vs); FF_DROP(ps); FF_DROP(pick);
    ff_texture_close(); ff_states_close(); ff_frame_close();
}
