#include "dx9.h"
extern FFTexture n_cache[W_OBJECTS];

typedef struct { float v[16][4]; } Inputs;

typedef struct {
    u32 stream,offset,type,usage,index,reg;
} Element;
typedef struct {
    Element e[16];
    u32 count,fvf,extended;
    struct { const u8 *data; u32 bytes,stride,divisor,extent; } src[16];
} Layout;

static float half_value(u16 h)
{
    u32 e=(h>>10)&31,m=h&1023;
    if (!e) return (h&32768 ? -1.f : 1.f)*(float)m/16777216.f;
    u32 bits=((u32)(h&32768)<<16)|((e==31 ? 255u : e+112)<<23)|(m<<13);
    float f;
    memcpy(&f,&bits,4); return f;
}

static void unpack(float v[4],u32 type,const u8 *p,u32 bytes)
{
    if (type<=3) memcpy(v,p,bytes);
    else if (type==4 || type==5 || type==8) {
        for (u32 j=0;j<4;++j) v[j]=p[type==4 && j<3 ? 2-j : j]/(type==5 ? 1.f : 255.f);
    } else if (type==13 || type==14) {
        u32 word;
        memcpy(&word,p,4);
        for (u32 j=0;j<3;++j,word>>=10) {
            int n=(int)(word&1023);
            if (type==14 && n>=512) n-=1024;
            v[j]=type==13 ? (float)n : n==-512 ? -1.f : n/511.f;
        }
    } else for (u32 j=0;j<bytes/2;++j) {
        u16 n;
        memcpy(&n,p+2*j,2);
        if (type>=15) v[j]=half_value(n);
        else if (type>=11) v[j]=n/65535.f;
        else if (type>=9) v[j]=n==32768 ? -1.f : (s16)n/32767.f;
        else v[j]=(float)(s16)n;
    }
}

static u32 argb(const float *v)
{
    u32 c=0;
    for (u32 i=0;i<4;++i) {
        float x=v[i];
        c|=(!(x>0) ? 0 : x>=1 ? 255u : (u32)(255*x+.5f))<<(i==3 ? 24 : 16-8*i);
    }
    return c;
}

static const u32 lengths[]={4,8,12,16,4,4,4,8,4,4,8,4,8,4,4,4,8};

static int layout(Layout *l,const FFProgram *vs,u32 va,u32 stride,int up)
{
    const u32 *sem=vs ? n_semantics(vs) : NULL;
    u32 f=nine.fvf;
    l->fvf=f;
    if (nine.decl) {
        WObject *decl=n_obj(nine.decl);
        l->count=decl->bytes/8-1;
        for (u32 i=0;i<l->count;++i) {
            u32 q=decl->data+i*8;
            l->e[i]=(Element){rd16(q),rd16(q+2),rd8(q+4),rd8(q+6),rd8(q+7),i};
            if (l->e[i].usage==9) l->fvf|=4;
            if (l->e[i].usage==10) l->fvf|=64u<<!!l->e[i].index;
        }
    } else {
        u32 uv=(f>>8)&15;
        if (((f&14)!=2 && (f&14)!=4) || uv>8) return 0;
        l->e[l->count++]=(Element){0,0,f&4 ? 3u : 2u,f&4 ? 9u : 0u,0,0};
        if (f&16) l->e[l->count++]=(Element){0,0,2,3,0,0};
        if (f&32) l->e[l->count++]=(Element){0,0,0,4,0,0};
        for (u32 k=0;k<2;++k) if (f&(64u<<k)) l->e[l->count++]=(Element){0,0,4,10,k,0};
        for (u32 k=0;k<uv;++k) l->e[l->count++]=(Element){0,0,((f>>(16+2*k))+1)&3,5,k,0};
    }
    u32 offset=0;
    for (u32 i=0;i<l->count;++i) {
        Element *e=l->e+i;
        if (!nine.decl) { e->offset=offset; offset+=lengths[e->type]; }
        e->reg=i;
        if (!vs && e->usage==5 && (e->index>=2 || e->type!=1)) l->extended=1;
        if (sem) {
            e->reg=16;
            for (u32 j=0;j<16;++j) if (sem[j]==1+e->usage+16*e->index) e->reg=j;
        }
        u32 k=e->stream;
        if (up) {
            if (k || !va || !stride || stride>1024) return 0;
            l->src[k].stride=stride;
            l->src[k].bytes=UINT32_MAX-va;
        } else if (!l->src[k].data) {
            Stream9 v=nine.streams[k];
            if (!v.vb) return 0;
            WObject *vb=n_obj(v.vb);
            if (vb->locked || v.offset>=vb->bytes) return 0;
            l->src[k].bytes=vb->bytes-v.offset;
            l->src[k].data=w_span(vb->data+v.offset,l->src[k].bytes,0);
            if (!l->src[k].data) return 0;
            l->src[k].stride=v.stride;
            if (v.freq>>30==2) l->src[k].divisor=v.freq&0x3fffffff;
        }
        u32 end=e->offset+lengths[e->type];
        if (l->src[k].extent<end) l->src[k].extent=end;
        if (end>l->src[k].bytes || (l->src[k].stride && end>l->src[k].stride)) return 0;
    }
    return 1;
}

static int decode(const Layout *l,u32 va,u32 index,u32 instance,FFVertex *v,Inputs *in)
{
    v->p[3]=1; v->diffuse=UINT32_MAX;
    if (in) for (u32 j=0;j<16;++j) in->v[j][3]=1;
    for (u32 i=0;i<l->count;++i) {
        const Element *e=l->e+i;
        u32 k=e->stream,div=l->src[k].divisor,stride=l->src[k].stride;
        u64 off=(u64)(div ? instance/div : index)*stride;
        u32 bytes=l->src[k].bytes;
        u32 extent=l->src[k].extent;
        if (off>=bytes || extent>bytes-off) return 0;
        const u8 *p=va ? w_span(va+(u32)off,extent,0) : l->src[k].data+off;
        if (!p) return 0;
        float a[4]={0,0,0,1};
        unpack(a,e->type,p+e->offset,lengths[e->type]);
        if (in && l->extended && e->usage==5 && e->index<8) memcpy(in->v[4+e->index],a,16);
        if (in && !l->extended && e->reg<16) memcpy(in->v[e->reg],a,16);
        if (e->index==0 && (!e->usage || e->usage==9)) memcpy(v->p,a,16);
        if (e->usage==3) memcpy(v->n,a,12);
        if (e->usage==5 && e->index<2) memcpy(v->uv+2*e->index,a,8);
        if (e->usage==10 && e->index<2) *(e->index ? &v->specular : &v->diffuse)=argb(a);
    }
    if (l->extended) {
        memcpy(in->v[0],v->p,16); memcpy(in->v[1],v->n,12);
        unpack(in->v[2],4,(const u8 *)&v->diffuse,4);
        unpack(in->v[3],4,(const u8 *)&v->specular,4);
    }
    return 1;
}

/* ProcessVertices uses exactly the same declarations, SM2 semantics and
 * guest-span validation as a draw. Decode before touching an aliased VB. */
u32 n_process(const u32 *a)
{
    u32 count=a[3];
    if (!a[4] || !count || count>1048576 || a[1]>UINT32_MAX-count || (a[6]&~1u)) return BAD;
    nine.regs[0].b[0][3]=0;
    if (a[5] || !nine.vs) return UNSUP;
    WObject *dst=n_obj(a[4]);
    if (dst->type!=N_VB || dst->locked || !dst->flags || ((u64)a[2]+count)*12>dst->bytes) return BAD;
    FFProgram *vs=n_program(n_obj(nine.vs));
    Layout l={0};
    if (!vs || !layout(&l,vs,0,0,0)) return BAD;
    FFVertex *v=calloc(count,sizeof *v);
    Inputs *in=calloc(count,sizeof *in);
    u32 hr=OOM;
    if (in && v) {
        hr=BAD;
        u32 i=0;
        while (i<count && decode(&l,0,a[1]+i,0,v+i,in+i)) ++i;
        if (i==count) hr=n_dispatch(in,v,count,dst,a[2],a[6]);
    }
    free(v); free(in);
    return hr;
}

/* The shared fixed-function path owns stages 0..7. PS 2.0 exposes eight
 * more samplers, independent of the texture-coordinate register count. */
static int draw_program(FFState *state,FFDraw *draw,ID3D11ShaderResourceView **views)
{

    int used=0,ok=0;
    for (u32 i=0;i<8;++i) if (views[i]) {
        const u32 *s=nine.sampler[i+8];
        D3D11_SAMPLER_DESC d={0};
        d.AddressU=(D3D11_TEXTURE_ADDRESS_MODE)s[1];
        d.AddressV=(D3D11_TEXTURE_ADDRESS_MODE)s[2];
        d.AddressW=(D3D11_TEXTURE_ADDRESS_MODE)s[3];
        d.Filter=(D3D11_FILTER)((s[5]==2 ? 4 : 0)|(s[6]==2 ? 16 : 0)|(s[7]==2));
        d.ComparisonFunc=D3D11_COMPARISON_NEVER;
        d.MaxAnisotropy=1;
        d.MaxLOD=s[7] ? 14.f : 0.f;
        memcpy(&d.MipLODBias,s+8,4);
        ff_sampler_limits(&d,s[4],s[9],s[10],s[5]==3 || s[6]==3);
        ID3D11SamplerState *sampler=ff_sampler(&d);
        if (!sampler) return 0;
        /* Bind before another lookup can evict this cache entry. */
        ID3D11DeviceContext_PSSetSamplers(g_gfx.ctx,i+8,1,&sampler);
        used=1;
    }
    if (used) {
        ID3D11DeviceContext_PSSetShaderResources(g_gfx.ctx,8,8,views);
    }
    if (n_measure()) {
        ok=ff_draw(state,draw);
        n_measure_end();
    }
    if (used) {
        ID3D11ShaderResourceView *empty[8]={0};
        ID3D11DeviceContext_PSSetShaderResources(g_gfx.ctx,8,8,empty);
    }
    return ok;
}

#include "dx9_fit.h"

static int submit(FFDraw *draw)
{
    if (!n_target()) return 0;
    Image9 *s=&n_obj(nine.target)->d3d9;
    draw->width=s->w; draw->height=s->h;
    draw->offscreen=nine.target!=nine.back;
    draw->regs=nine.regs;
    if (nine.ps) draw->ps=n_program(n_obj(nine.ps));
    if ((nine.vs && !draw->vs) || (nine.ps && !draw->ps)) return 0;
    FFImage levels[9][84];
    ID3D11ShaderResourceView *views[8]={0};
    for (u32 k=0;k<8;++k) {
        memcpy(nine.regs[1].bump[k],nine.ff.stage[k]+7,16);
        memcpy(nine.regs[1].b[k]+1,nine.ff.stage[k]+22,8);
    }
    nine.regs[1].b[0][3]=nine.ff.rs[35];
    /* A binding nobody samples may be stale: locked, or the target itself. */
    u32 sampled=nine.ps ? n_sampled(draw->ps) : n_fixed_sampled();
    for (u32 k=0;k<16;++k) if (nine.tex[k] && (sampled>>k&1)) {
        WObject *o=n_obj(nine.tex[k]);
        if (o->locked || (o->d3d9.usage&2) || n_obj(nine.target)->d3d9.parent==o->va) return 0;
        FFTexture *texture=n_cache+(o-w_objects);
        FFImage *images=levels[k<8 ? k : 8];
        if (k<8) {
            draw->texture[k]=texture;
            draw->address[k]=o->data; draw->image[k]=images;
        }
        if (!n_upload(o,texture,images)) return 0;
        if (k>=8) views[k-8]=texture->srv;
    }
    if (g_scrub_pick_active) {
        u32 fp=w_thread->cpu.ebp;
        while (draw->caller_count<8 && w_span(fp,8,0) && w_code_page(rd32(fp+4))) {
            draw->callers[draw->caller_count++]=rd32(fp+4);
            if (rd32(fp)<=fp) break;
            fp=rd32(fp);
        }
    }
    FFState state=nine.ff;
    if (!nine.depth) state.rs[7]=state.rs[52]=0;
    state.depth_bits9=nine.depth && n_obj(nine.depth)->d3d9.format==80 ? 16 : 24;
    FFRegisters regs[2];
    if (!nine.ps) {
        memcpy(regs,nine.regs,sizeof regs);
        draw->regs=regs;
        draw->ps=n_fixed(regs+1);
        if (!draw->ps) return 0;
        if (!nine.vs) n_fit(&state,draw,regs+1);
    }
    /* Capture the winning fragment ID alongside colour when an offscreen
     * copy needs it, or when a second draw would double-count occlusion. */
    u32 id=0;
    if (g_scrub_pick_active && (draw->offscreen || nine.active_queries)) {
        D3D11_VIEWPORT v={(float)state.vp[0],(float)state.vp[1],(float)state.vp[2],
            (float)state.vp[3],state.min_z,state.max_z};
        id=ff_pick(&state,draw,&v);
        if (!id) scrub_pick_fail("D3D9 draw metadata");
    }
    int through=g_scrub_pick_active && n_tags_through(draw,sampled);
    if (g_scrub_pick_active && !id && !through) n_scene_tags(draw,sampled);
    if (!n_raster(&state,draw,id)) return 0;
    if (id || through) g_scrub_pick_active=0;
    int ok=draw_program(&state,draw,views);
    if (id || through) {
        g_scrub_pick_active=1;
        if (id && !through && !draw->offscreen && ok) {
            u32 rect[]={0,0,s->w,s->h};
            n_blit_tags(n_obj(nine.back),rect,rect,1);
        }
    }
    return ok;
}

#include "dx9_geometry.h"

u32 n_draw(u32 slot,const u32 *a)
{
    int indexed=slot==82 || slot==84,up=slot>=83;
    u32 prim=a[1],count=a[slot==81 ? 3 : slot==82 ? 6 : slot==83 ? 2 : 4];
    if (!prim || prim>6 || !count || count>1048576) return BAD;
    u32 n=prim==1 ? count : prim==2 ? 2*count : prim==3 ? count+1 : prim==4 ? 3*count : count+2;
    u32 size=prim==6 ? 3*count : n;
    u32 stride=up ? a[indexed ? 8 : 4] : 0;
    u32 va=up ? a[indexed ? 7 : 3] : 0,ip=0,step=0;
    u32 freq=nine.streams[0].freq;
    u32 instances=!up && freq>>30==1 ? freq&0x3fffffff : 1;
    if (instances>1 && (!indexed || prim==3 || prim==5)) return UNSUP;
    if (!instances || size>1048576/instances || (!up && indexed && !nine.ib)) return BAD;
    if (!g_gfx.dev && !ff_begin(w_frames,32)) return BAD;
    FFProgram *vs=nine.vs ? n_program(n_obj(nine.vs)) : NULL;
    Layout l={0};
    if ((nine.vs && !vs) || !layout(&l,vs,va,stride,up)) return BAD;
    if (!vs && !(l.fvf&4) && nine.ff.rs[152]) l.extended=1;
    if (l.extended) {
        vs=n_fixed_vertex();
        if (!vs) return BAD;
    }
    if (indexed) {
        if (up) { ip=a[5]; step=a[6]==101 ? 2 : a[6]==102 ? 4 : 0; }
        else {
            WObject *ib=n_obj(nine.ib);
            step=ib->d3d9.format==101 ? 2 : 4;
            if (ib->locked || ((u64)a[5]+n)*step>ib->bytes) return BAD;
            ip=ib->data+a[5]*step;
        }
        if (!step) return BAD;
    }
    FFGeometry g={0};
    FFDraw draw={.vs=vs,.fvf=l.fvf,.prim=prim==6 ? 4 : prim,.count=size*instances,.pc=w_thread->site};
    int ok=prepare_draw(&draw,&g,&l,a,slot,n,va,ip,step,instances) && submit(&draw);
    if (up && ok) {
        n_set(&nine.streams[0].vb,0);
        nine.streams[0].offset=nine.streams[0].stride=0;
        if (indexed) n_set(&nine.ib,0);
    }
    return ok ? 0 : BAD;
}
