/* Keep the guest binding references alive independently of guest Release.
   Replay the same typed setters after rebuilding resources on load. */
#include "bridge.h"

static void *state_ptr(Machine *m,u64 a,UINT kind)
{
    void *p=HOST(a,kind);
    if(!p && kind==BLEND) p=HOST(a,BLEND1);
    if(!p && kind==RASTER) p=HOST(a,RASTER1);
    return p;
}
static int assign(Machine *m,u64 *slot,u64 a,UINT kind)
{
    if(a && !state_ptr(m,a,kind)) return 0;
    dx_bind(m,slot,a);return 1;
}
static int array(Machine *m,u64 *slots,UINT start,UINT n,u64 a,UINT maxn,UINT kind)
{
    if(start>maxn || n>maxn-start) return 0;
    for(UINT i=0;i<n;i++)
        if(!assign(m,slots+start+i,a?GET(a+8*i,8):0,kind)) return 0;
    return 1;
}
static void numbers(Machine *m,UINT *dst,u64 a,UINT n)
{
    if(a) memcpy(dst,R(a,4ull*n),4ull*n);
    else memset(dst,0,4ull*n);
}

enum { SHADER, CONSTANT, TEXTURE, SAMPLE };
/* SDK method -> stage and operation, with zero reserved for other calls.
   Keep one table for the fast comparison and the actual setter. */
enum { RANGE=4 };
#define KEY(j,op) (1+8*(j)+(op))
#define KEYS(j,sh,cb,tex,smp,range) [sh]=KEY(j,SHADER),[cb]=KEY(j,CONSTANT), \
    [tex]=KEY(j,TEXTURE),[smp]=KEY(j,SAMPLE),[range]=KEY(j,RANGE)
static const u8 keys[SLOTS]={
    KEYS(0,11,7,25,26,119),KEYS(1,23,22,31,32,122),KEYS(2,9,16,8,10,123),
    KEYS(3,60,62,59,61,120),KEYS(4,64,66,63,65,121),KEYS(5,69,71,67,70,124)
};

/* Only the guest can change its private context state. Reject duplicates
   before taking the presenter lock and swapping both context states.
   SRVs, vertex/index buffers and outputs can be unbound by a resource
   conflict. UAV counts also have side effects. Always submit those. */
int dx_unchanged(Machine *m,UINT k)
{
    if(!keys[k] && k!=17 && k!=24 && k!=35 && k!=36 && k!=43 && k!=44 && k!=45) return 0;
    Pipeline *p=&dx_state(m)->pipe;
    u64 a=m->cpu.rdx,b=m->cpu.r8;
    UINT n=(UINT)a;
    switch(k){
    case 17:return p->layout==a;
    case 24:return p->topology==n;
    case 35:{
        static const FLOAT ones[4]={1,1,1,1};
        if(p->blend!=a || p->mask!=(UINT)m->cpu.r9) return 0;
        return !memcmp(p->factors,b?(const void *)R(b,16):ones,16);
    }
    case 36:return p->depth==a && p->stencil==(UINT)b;
    case 43:return p->raster==a;
    case 44:return n==p->nvp && n<=16 && (!n || !memcmp(p->vp,R(b,24ull*n),24ull*n));
    case 45:return n==p->nrect && n<=16 && (!n || !memcmp(p->rect,R(b,16ull*n),16ull*n));
    }
    UINT key=keys[k]-1,j=key/8,op=key%8;
    Stage *s=p->stage+j;
    if(op==SHADER) return !(UINT)m->cpu.r9 && s->shader==a;
    if((UINT)b!=1 || (op!=CONSTANT && op!=SAMPLE)) return 0;
    if(n>=(UINT)(op==CONSTANT?CB:SAMPS)) return 0;
    UINT valid=op==CONSTANT?gpu(m)->cb_valid[j]:gpu(m)->sampler_valid[j];
    if(!(valid&(1u<<n))) return 0;
    u64 slot=op==CONSTANT?s->cb[n]:s->sampler[n];
    return slot==(m->cpu.r9?GET(m->cpu.r9,8):0);
}

static void stage_set(Machine *m,UINT j,UINT op,UINT start,UINT n)
{
    Stage *s=&dx_state(m)->pipe.stage[j];
    ID3D11DeviceContext1 *c=gpu(m)->ctx;
    ID3D11Buffer *buf[CB];
    ID3D11ShaderResourceView *srv[SRVS];
    ID3D11SamplerState *sampler[SAMPS];
    for(UINT i=0;i<n;i++){
        if(op==CONSTANT) buf[i]=HOST(s->cb[start+i],BUF);
        if(op==TEXTURE) srv[i]=HOST(s->srv[start+i],SRV);
        if(op==SAMPLE) sampler[i]=HOST(s->sampler[start+i],SAMPLER);
    }
#define STAGE(id,t) case id: \
    if(op==SHADER) ID3D11DeviceContext1_##t##SetShader(c,HOST(s->shader,t),NULL,0); \
    if(op==CONSTANT){ \
        if(s->size[start]) ID3D11DeviceContext1_##t##SetConstantBuffers1(c,start,n,buf,s->first+start,s->size+start); \
        else ID3D11DeviceContext1_##t##SetConstantBuffers(c,start,n,buf); \
    } \
    if(op==TEXTURE) ID3D11DeviceContext1_##t##SetShaderResources(c,start,n,srv); \
    if(op==SAMPLE) ID3D11DeviceContext1_##t##SetSamplers(c,start,n,sampler); \
    break
    switch(j){
    STAGE(0,VS);
    STAGE(1,GS);
    STAGE(2,PS);
    STAGE(3,HS);
    STAGE(4,DS);
    STAGE(5,CS);
    }
}
static u32 shader_set(Machine *m,UINT j,UINT op,int range)
{
    Stage *s=&dx_state(m)->pipe.stage[j];
    if(op==SHADER){
        if(U(3) || !assign(m,&s->shader,A(1),VS+j)) return INVALID;
        stage_set(m,j,op,0,0);return 0;
    }
    UINT start=U(1),n=U(2);
    if(!n) return 0;
    /* Invalidate before array() can fail part way through. A range bind
       cannot certify a subsequent whole-buffer setter. */
    UINT *valid=op==CONSTANT?&gpu(m)->cb_valid[j]:op==SAMPLE?&gpu(m)->sampler_valid[j]:NULL;
    if(valid && start<32 && n<=16) *valid&=~(((1u<<n)-1)<<start);
    if(op==CONSTANT){
        if(!array(m,s->cb,start,n,A(3),CB,BUF)) return INVALID;
        numbers(m,s->first+start,range?A(4):0,n);
        numbers(m,s->size+start,range?A(5):0,n);
    }else if(op==TEXTURE){
        if(!array(m,s->srv,start,n,A(3),SRVS,SRV)) return INVALID;
    }else if(!array(m,s->sampler,start,n,A(3),SAMPS,SAMPLER)) return INVALID;
    stage_set(m,j,op,start,n);
    if(valid && !range) *valid|=((1u<<n)-1)<<start;
    return 0;
}
static void vertex(Machine *m,Pipeline *p,UINT start,UINT n)
{
    ID3D11Buffer *buf[32];
    for(UINT i=0;i<n;i++) buf[i]=HOST(p->vb[start+i],BUF);
    ID3D11DeviceContext_IASetVertexBuffers(DC,start,n,buf,p->strides+start,p->offsets+start);
}
static void outputs(Machine *m,Pipeline *p,UINT n,UINT start,UINT count,const UINT *counts)
{
    ID3D11RenderTargetView *rt[8]={0};
    ID3D11UnorderedAccessView *uav[UAVS]={0};
    for(UINT i=0;i<p->nrt;i++) rt[i]=HOST(p->rt[i],RTV);
    if(count!=UINT_MAX) for(UINT i=0;i<count;i++) uav[i]=HOST(p->om[start+i],UAV);
    ID3D11DeviceContext_OMSetRenderTargetsAndUnorderedAccessViews(DC,n,n==UINT_MAX?NULL:rt,
        HOST(p->ds,DSV),start,count,count==UINT_MAX?NULL:uav,counts);
}
static void compute(Machine *m,Pipeline *p,UINT start,UINT n,const UINT *counts)
{
    ID3D11UnorderedAccessView *views[UAVS];
    for(UINT i=0;i<n;i++) views[i]=HOST(p->cs[start+i],UAV);
    ID3D11DeviceContext_CSSetUnorderedAccessViews(DC,start,n,views,counts);
}
static u32 targets(Machine *m,Pipeline *p,UINT k)
{
    UINT n=U(1),start=k==34?U(4):0,count=k==34?U(5):UINT_MAX;
    if(n!=UINT_MAX){
        if(!array(m,p->rt,0,n,A(2),8,RTV) || !assign(m,&p->ds,A(3),DSV)) return INVALID;
        array(m,p->rt,n,8-n,0,8,RTV);p->nrt=n;
        array(m,p->om,0,n,0,UAVS,UAV);
    }
    const UINT *counts=NULL;
    if(count!=UINT_MAX){
        if(!array(m,p->om,start,count,A(6),UAVS,UAV)) return INVALID;
        if(A(7)) counts=(UINT *)R(A(7),4ull*count);
    }
    outputs(m,p,n,start,count,counts);return 0;
}
static void apply(Machine *m,Pipeline *p,UINT k)
{
    switch(k){
    case 17:ID3D11DeviceContext_IASetInputLayout(DC,HOST(p->layout,LAYOUT));break;
    case 19:ID3D11DeviceContext_IASetIndexBuffer(DC,HOST(p->ib,BUF),(DXGI_FORMAT)p->index_format,p->index_offset);break;
    case 24:ID3D11DeviceContext_IASetPrimitiveTopology(DC,(D3D11_PRIMITIVE_TOPOLOGY)p->topology);break;
    case 35:ID3D11DeviceContext_OMSetBlendState(DC,state_ptr(m,p->blend,BLEND),p->factors,p->mask);break;
    case 36:ID3D11DeviceContext_OMSetDepthStencilState(DC,HOST(p->depth,DEPTH),p->stencil);break;
    case 43:ID3D11DeviceContext_RSSetState(DC,state_ptr(m,p->raster,RASTER));break;
    case 44:ID3D11DeviceContext_RSSetViewports(DC,p->nvp,p->vp);break;
    case 45:ID3D11DeviceContext_RSSetScissorRects(DC,p->nrect,p->rect);break;
    }
}
void dx_rebind(Machine *m)
{
    Pipeline *p=&dx_state(m)->pipe;
    static const UINT ops[]={17,19,24,35,36,43,44,45};
    for(UINT i=0;i<8;i++) apply(m,p,ops[i]);
    vertex(m,p,0,32);
    UINT limit=ID3D11Device_GetFeatureLevel(DEV)>=D3D_FEATURE_LEVEL_11_1?64:8;
    outputs(m,p,p->nrt,p->nrt,limit-p->nrt,NULL);
    compute(m,p,0,limit,NULL);
    for(UINT j=0;j<STAGES;j++){
        stage_set(m,j,SHADER,0,0);
        for(UINT i=0;i<CB;i++) stage_set(m,j,CONSTANT,i,1);
        stage_set(m,j,TEXTURE,0,SRVS);
        stage_set(m,j,SAMPLE,0,SAMPS);
    }
}
static void reset(Machine *m,Pipeline *p)
{
    for(UINT j=0;j<STAGES;j++){
        Stage *s=p->stage+j;
        dx_drop(m,s->shader);
        array(m,s->cb,0,CB,0,CB,BUF);
        array(m,s->srv,0,SRVS,0,SRVS,SRV);
        array(m,s->sampler,0,SAMPS,0,SAMPS,SAMPLER);
    }
    array(m,p->vb,0,32,0,32,BUF);
    array(m,p->rt,0,8,0,8,RTV);
    array(m,p->cs,0,UAVS,0,UAVS,UAV);
    array(m,p->om,0,UAVS,0,UAVS,UAV);
    dx_drop(m,p->layout);dx_drop(m,p->ib);dx_drop(m,p->ds);
    dx_drop(m,p->blend);dx_drop(m,p->depth);dx_drop(m,p->raster);
    memset(gpu(m)->cb_valid,0,sizeof gpu(m)->cb_valid);
    memset(gpu(m)->sampler_valid,0,sizeof gpu(m)->sampler_valid);
    memset(p,0,sizeof *p);p->mask=UINT_MAX;
    for(UINT i=0;i<4;i++) p->factors[i]=1;
}
u32 dx_bindings(Machine *m,UINT k)
{
    if(keys[k]){
        UINT key=keys[k]-1,op=key%8;
        return shader_set(m,key/8,op==RANGE?CONSTANT:op,op==RANGE);
    }
    Pipeline *p=&dx_state(m)->pipe;
    u64 a=A(1),b=A(2);
    UINT start=U(1),n=U(2);
    switch(k){
    case 17:if(!assign(m,&p->layout,a,LAYOUT)) return INVALID;break;
    case 18:
        if(!array(m,p->vb,start,n,A(3),32,BUF)) return INVALID;
        numbers(m,p->strides+start,A(4),n);numbers(m,p->offsets+start,A(5),n);
        vertex(m,p,start,n);return 0;
    case 19:
        if(!assign(m,&p->ib,a,BUF)) return INVALID;
        p->index_format=n;p->index_offset=U(3);break;
    case 24:p->topology=start;break;
    case 33:case 34:return targets(m,p,k);
    case 35:
        if(!assign(m,&p->blend,a,BLEND)) return INVALID;
        if(b) memcpy(p->factors,R(b,16),16);
        else for(UINT i=0;i<4;i++) p->factors[i]=1;
        p->mask=U(3);break;
    case 36:if(!assign(m,&p->depth,a,DEPTH)) return INVALID;p->stencil=n;break;
    case 43:if(!assign(m,&p->raster,a,RASTER)) return INVALID;break;
    case 44:
        if(start>16) return INVALID;
        p->nvp=start;if(start) memcpy(p->vp,R(b,24ull*start),24ull*start);break;
    case 45:
        if(start>16) return INVALID;
        p->nrect=start;if(start) memcpy(p->rect,R(b,16ull*start),16ull*start);break;
    case 68:
        if(!array(m,p->cs,start,n,A(3),UAVS,UAV)) return INVALID;
        compute(m,p,start,n,A(4)?(UINT *)R(A(4),4ull*n):NULL);return 0;
    case 110:ID3D11DeviceContext_ClearState(DC);reset(m,p);return 0;
    default:return UNSUPPORTED;
    }
    apply(m,p,k);return 0;
}
