/* SM1/2 arithmetic and texture instructions. Input tokens are retained
 * verbatim for GetFunction. Only numeric fields enter generated HLSL. */
#include "dx9.h"
#include <stdarg.h>

typedef struct {
    char text[65536];
    u32 at,vertex,version,defs[256],written,pads,dimensions[16],depthOut;
    u32 semantic[16],declared,literals[256][4];
    u32 depth,stack[16],ints,bools,control;
    char pending[96];
} Lower;
typedef struct { FFProgram gpu; ID3D11ComputeShader *cs; u32 *tokens,bytes,semantic[16],declared,dimensions[8],sampled; } Entry;
/* A full pixel cache must not evict the vertex program for this draw. */
enum { SLOTS=4096 };
static Entry cache[2*SLOTS];
static u64 keys[2*SLOTS];
/* Tokens never change. The key detects eviction, va a recycled object. */
static struct { Entry *entry; u64 key; u32 va; } memo[W_OBJECTS];

static u64 digest(u64 h,const void *data,size_t size)
{
    const u8 *p=data;
    while (size--) h=(h^*p++)*1099511628211ull;
    return h;
}

static int emit(Lower *l,const char *fmt,...)
{
    va_list args;
    va_start(args,fmt);
    int n=vsnprintf(l->text+l->at,sizeof l->text-l->at,fmt,args);
    va_end(args);
    if (n<0 || (size_t)n>=sizeof l->text-l->at) { l->at=sizeof l->text; return 0; }
    l->at+=(u32)n; return 1;
}

#include "dx9_operands.h"

static int flow(Lower *l,u32 op,u32 control,const u32 *w)
{
    if (l->version!=512) return 0;
    static const char *cmp[]={"",">","==",">=","<","!=","<="};
    char a[160],b[160];
    u32 n=w[0]&2047;
    switch (op) {
    case 47: case 48:
        if (n>=16 || kind(w[0])!=(op==47 ? 14u : 7u)) return 0;
        if (op==47) {
            l->bools|=1u<<n;
            return emit(l,"float4 bool%u=%u;\n",n,!!w[1]);
        }
        l->ints|=1u<<n;
        return emit(l,"float4 int%u=asint(uint4(%uu,%uu,%uu,%uu));\n",n,w[1],w[2],w[3],w[4]);
    case 38: case 40: case 41:
        if (l->depth>=16 || !operand(l,w[0],a)) return 0;
        l->stack[l->depth++]=op==38 ? 39 : 43;
        if (op==38) return emit(l,"for(int j%u=0;j%u<clamp((int)%s.x,0,255);++j%u){\n",l->depth,l->depth,a,l->depth);
        if (op==40) return emit(l,"if(%s.x!=0){\n",a);
        if (!control || control>6 || !operand(l,w[1],b)) return 0;
        return emit(l,"if(%s.x%s%s.x){\n",a,cmp[control],b);
    case 42: return l->depth && l->stack[l->depth-1]==43 && emit(l,"}else{\n");
    case 39: case 43:
        return l->depth && l->stack[--l->depth]==op && emit(l,"}\n");
    case 44: case 45:
        if (op==44) return emit(l,"break;\n");
        if (!control || control>6 || !operand(l,w[0],a) || !operand(l,w[1],b)) return 0;
        return emit(l,"if(%s.x%s%s.x)break;\n",a,cmp[control],b);
    default: return 0;
    }
}

static int instruction(Lower *l,u32 op,u32 *w,int pair)
{
    if (!op || op==0xfffd) return 1;
    if ((op>=38 && op<=45) || op==47 || op==48) return flow(l,op,l->control,w);
    u32 dst=w[0],num=dst&2047,shift=dst>>24&15;
    if (op==31) {
        if (l->vertex) {
            u32 i=w[1]&2047,usage=dst&31,index=(dst>>16)&15;
            if (kind(w[1])!=1 || i>=16 || usage>13 || l->semantic[i]) return 0;
            l->semantic[i]=1+usage+16*index;
            l->declared=1;
            return 1;
        }
        if (kind(w[1])!=10) return kind(w[1])==1 || kind(w[1])==3;
        u32 dim=dst>>27&15;
        if (dim<2 || dim>4 || (w[1]&2047)>=16) return 0;
        l->dimensions[w[1]&15]=dim;
        return 1;
    }
    if (op==81) {
        if (kind(dst)!=2 || num>=(l->vertex ? 256u : 32u) || l->defs[num]) return 0;
        l->defs[num]=1;
        memcpy(l->literals[num],w+1,16);
        return emit(l,"float4 def%u=asfloat(uint4(%uu,%uu,%uu,%uu));\n",num,w[1],w[2],w[3],w[4]);
    }
    char target[64],mask[5]={0},a[160]="",b[160]="",c[160]="";
    if (!reg(l,dst,target,1)) return 0;
    if (op==65) return emit(l,"clip(%s.xyz);\n",target);
    for (u32 i=0,j=0;i<4;++i) if (dst&(65536u<<i)) mask[j++]="xyzw"[i];
    if (!mask[0]) return 0;
    int count=arity(op,l->version);
    if (count>1 && !operand(l,w[1],a)) return 0;
    if (count>2 && op!=66 && !operand(l,w[2],b)) return 0;
    if (count>3 && !operand(l,w[3],c)) return 0;
    emit(l,"{float4 q=");
    switch (op) {
    case 1: emit(l,"%s",a); break;
    case 46: emit(l,"round(%s)",a); break;
    case 2: case 3: case 5: emit(l,"%s%c%s",a,op==2 ? '+' : op==3 ? '-' : '*',b); break;
    case 4: emit(l,"%s*%s+%s",a,b,c); break;
    case 6: emit(l,"rcp(%s.x)",a); break;
    case 7: emit(l,"rsqrt(abs(%s.x))",a); break;
    case 8: emit(l,"dot(%s.xyz,%s.xyz)",a,b); break;
    case 9: emit(l,"dot(%s,%s)",a,b); break;
    case 10: case 11: emit(l,"%s(%s,%s)",op==10 ? "min" : "max",a,b); break;
    case 12: case 13: emit(l,"float4(%s%s%s)",a,op==12 ? "<" : ">=",b); break;
    case 78:
        if (l->version<512) {
            emit(l,"float4(exp2(floor(%s.x)),frac(%s.x),exp2(%s.x),1)",a,a,a); break;
        }
        /* fall through */
    case 14: emit(l,"exp2(%s.x)",a); break;
    case 79:
        if (l->version<512) {
            emit(l,"0;float x=abs(%s.x),e=floor(log2(x));q=float4(e,x/exp2(e),log2(x),1)",a); break;
        }
        /* fall through */
    case 15: emit(l,"log2(abs(%s.x))",a); break;
    case 16: emit(l,"lit(%s.x,%s.y,%s.w)",a,a,a); break;
    case 17: emit(l,"float4(1,%s.y*%s.y,%s.z,%s.w)",a,b,a,b); break;
    case 18: emit(l,"lerp(%s,%s,%s)",c,b,a); break;
    case 19: emit(l,"frac(%s)",a); break;
    case 20: case 21: case 22: case 23: case 24: {
        u32 rows=op==20 || op==22 ? 4 : op==24 ? 2 : 3;
        const char *suffix=op<=21 ? "" : ".xyz";
        emit(l,"float4(");
        for (u32 j=0;j<4;++j) {
            if (j) emit(l,",");
            if (j>=rows) emit(l,"0");
            else {
                if (!operand(l,w[2]+j,b)) return 0;
                emit(l,"dot(%s%s,%s%s)",a,suffix,b,suffix);
            }
        }
        emit(l,")"); break;
    }
    case 32: emit(l,"pow(abs(%s.x),%s.x)",a,b); break;
    case 33: emit(l,"float4(cross(%s.xyz,%s.xyz),1)",a,b); break;
    case 35: emit(l,"abs(%s)",a); break;
    case 36: emit(l,"%s*rsqrt(dot(%s.xyz,%s.xyz))",a,a,a); break;
    case 37: /* SM2 sincos uses two coefficient registers for the legacy polynomial. */
        if (l->version!=512 || kind(w[2])!=2 || kind(w[3])!=2 || (dst&0xc0000)) return 0;
        emit(l,"float4(cos(%s.x),sin(%s.x),0,0)",a,a); break;
    case 64:
        if (count==1) emit(l,"float4(saturate(%s.xyz),1)",target);
        else emit(l,"%s",a);
        break;
    case 67: case 68: case 89: {
        if (num>=8 || l->vertex) return 0;
        const char *base=op==89 ? a : target,*offset=op==89 ? b : a;
        if (op==89) emit(l,"float4("); else emit(l,"tex%u.Sample(samp%u,",num,num);
        emit(l,"%s.xy+mul(%s.xy,float2x2(bump[%u].xy,bump[%u].zw))",base,offset,num,num);
        if (op==89) emit(l,",0,1");
        emit(l,")");
        if (op==68) emit(l,"*saturate(%s.z*asfloat(B[%u].y)+asfloat(B[%u].z))",a,num,num);
        break;
    }
    case 71: case 73:
        if (l->pads>=2) return 0;
        emit(l,"%s;pad[%u]=dot(%s.xyz,%s.xyz)",target,l->pads++,target,a);
        break;
    case 83: case 85:
        if (num>=8 || l->vertex) return 0;
        if (op==83) emit(l,"tex%u.Sample(samp%u,float2(",num,num);
        emit(l,"dot(%s.xyz,%s.xyz)",target,a);
        if (op==83) emit(l,",0))");
        break;
    case 72: case 74: case 76: case 77: case 86:
        if (num>=8 || l->pads!=(op==72 ? 1u : 2u)) return 0;
        if (op==72) emit(l,"tex%u.Sample(samp%u,float2(pad.x,dot(%s.xyz,%s.xyz)))",num,num,target,a);
        else {
            if (num<2) return 0;
            emit(l,"0;float3 N=float3(pad,dot(%s.xyz,%s.xyz));",target,a);
            if (op==77) emit(l,"N=reflect(-float3(t[%u].w,t[%u].w,t[%u].w),normalize(N));",num-2,num-1,num);
            if (op==76) emit(l,"N=reflect(-%s.xyz,normalize(N));",b);
            if (op==86) emit(l,"q=float4(N,1)");
            else emit(l,"q=%s%u.Sample(samp%u,N)",l->dimensions[num]==4 ? "vol" : "cube",num,num);
        }
        l->pads=0;
        break;
    case 66: case 69: case 70: case 82: {
        u32 sampler=count==3 ? w[2]&2047 : num;
        if (sampler>=16 || l->vertex || (count==3 && kind(w[2])!=10)) return 0;
        u32 dim=l->dimensions[sampler];
        emit(l,"%s%u.%s(samp%u,%s.%s",dim==3 ? "cube" : dim==4 ? "vol" : "tex",sampler,
            count==3 && l->control==2 ? "SampleBias" : "Sample",sampler,count==1 ? target : a,
            dim>2 ? "xyz" : op==69 ? "wx" : op==70 ? "yz" : "xy");
        if (count==3 && l->control) emit(l,l->control==1 ? "/%s.w" : ",%s.w",a);
        emit(l,")");
        break;
    }
    case 80: case 88:
        emit(l,"(%s%s ? %s : %s)",a,op==88 ? ">=0" : l->version<260 ? ".w>.5" : ">.5",b,c); break;
    case 90: emit(l,"dot(%s.xy,%s.xy)+%s.x",a,b,c); break;
    case 91: case 92: emit(l,"%s(%s)",op==91 ? "ddx" : "ddy",a); break;
    default: return 0;
    }
    if (shift) emit(l,";q*=exp2(%d.0)",shift>7 ? (int)shift-16 : (int)shift);
    if (dst&0x100000) emit(l,";q=saturate(q)");
    if (l->vertex && kind(dst)==3 && op==1) emit(l,";q=floor(q)");
    if (pair) {
        if (l->pending[0]) return 0;
        snprintf(l->pending,sizeof l->pending,"%s.%s=co.%s;",target,mask,mask);
        return emit(l,";co=q;}\n");
    }
    int ok=emit(l,";%s.%s=q.%s;%s}\n",target,mask,mask,l->pending);
    l->pending[0]=0;
    return ok;
}

static u32 lower(Lower *l,u32 p,int vertex)
{
    if (!w_span(p,4,0)) return 0;
    u32 header=rd32(p),version=header&65535;
    if ((header>>16)!=(vertex ? 0xfffeu : 0xffffu) ||
        (version!=257 && version!=512 && (vertex || (version!=258 && version!=259 && version!=260)))) return 0;
    l->vertex=(u32)vertex; l->version=version;
    emit(l,"\ncbuffer Legacy:register(b1){float4 C[256];int4 I[16];uint4 B[16];float4 bump[8];};\n");
    for (u32 i=2;i<16;++i) emit(l,"Texture2D tex%u:register(t%u);SamplerState samp%u:register(s%u);\n",i,i,i,i);
    for (u32 i=0;i<16;++i) emit(l,"TextureCube cube%u:register(t%u);Texture3D vol%u:register(t%u);\n",i,i,i,i);
    emit(l,"%s",vertex ? N_RASTER N_CLIP : N_VISIBILITY);
    if (vertex) emit(l,"float4 readConst(int idx);\nPixel program(float4 v[16]:TEXCOORD0,out float4 ca:SV_ClipDistance0,out float2 cb:SV_ClipDistance1){"
        /* Integer elements arrive as raw bits. B[0].w marks their registers. */
        "[unroll]for(int e=0;e<16;++e)if((B[0].w>>e)&1)v[e]=(float4)asint(v[e]);\n"
        "Pixel o=(Pixel)0;o.diffuse=1;");
    else emit(l,"float4 shade(Pixel px,out float z){scissorTest(px.p);float4 depthOut=0;float4 v[2]={px.diffuse,px.specular};");
    emit(l,"float4 r[32]=(float4[32])0,t[8]=(float4[8])0,addr=0,fogOut=1,pointSize=1,colorOut=0,co=0;float2 pad=0;\n");
    if (!vertex) emit(l,"[unroll]for(int j=0;j<8;++j)t[j]=px.coords[j];\n");
    for (u32 i=1;i<16384;) {
        if (p>UINT32_MAX-4*i || !w_span(p+4*i,4,0)) return 0;
        u32 token=rd32(p+4*i++),op=token&65535;
        if (token==65535) {
            if (!w_span(p,i*4,0) || l->depth || l->pending[0] || l->pads) return 0;
            if ((vertex || version==512) && !l->written) return 0;
            /* Only color and fog registers saturate before interpolation. */
            if (vertex) emit(l,"[unroll]for(int j=0;j<8;++j)o.coords[j]=t[j];o.uv=float4(t[0].xy,t[1].xy);"
                "o.diffuse=saturate(o.diffuse);o.specular=saturate(o.specular);o.visibility=saturate(fogOut.x);"
                "clip9(o.p,ca,cb);\n#ifndef PROCESS9\no.p.xy+=float2(1,-1)*o.p.w/vp.zw;\n#endif\nreturn o;}\n");
            else emit(l,"float4 result=%s;if(alphaTest.x&&!compare(alphaTest.y,(uint)(saturate(result.a)*255+.5),alphaTest.z))discard;\n"
                "if(fog.x)result.rgb=lerp(fogColor.rgb,result.rgb,n_visibility(px,B[0].w));\n"
                "z=depthOut.x;return result;}\n"
                "#ifdef PICK_PASS\n[earlydepthstencil] void program(Pixel px){float z;float4 c=shade(px,z);"
                "%sscrub_pick_write(px.p,c.a);}\n#else\n%s\n#endif\n",
                version==512 ? "colorOut" : "r[0]",l->depthOut ? "px.p.z=z;" : "",
                l->depthOut ? "float4 program(Pixel px,out float z:SV_Depth,out float4 id:SV_Target1):SV_Target{id=tag9;id.z=px.p.z;return shade(px,z);}"
                            : "float4 program(Pixel px,out float4 id:SV_Target1):SV_Target{id=tag9;id.z=px.p.z;float z;return shade(px,z);}");
            if (vertex) {
                emit(l,"float4 readConst(int idx){\n");
                for (u32 k=0;k<256;++k) if (l->defs[k]) {
                    const u32 *v=l->literals[k];
                    emit(l,"if(idx==%u)return asfloat(uint4(%uu,%uu,%uu,%uu));\n",k,v[0],v[1],v[2],v[3]);
                }
                emit(l,"return C[idx];}\n");
            }
            return l->at<sizeof l->text ? i*4 : 0;
        }
        if (op==65534) { i+=(token>>16)&32767; continue; }
        u32 n=(u32)arity(op,version),w[5]={0};
        l->control=(token>>16)&255;
        u32 words=version==512 ? (token>>24)&15 : n;
        if (words>16384-i || n>words || (token&0x10000000) || ((token&0x40000000) && !l->pending[0])) return 0;
        u32 end=i+words;
        if (!w_span(p,4*end,0)) return 0;
        for (u32 j=0;j<n;++j) {
            if (i==end) return 0;
            w[j]=rd32(p+4*i++);
            if (version==512 && op!=81 && op!=48 && op!=47 && (w[j]&8192)) {
                if (!vertex || !j || kind(w[j])!=2 || i==end || !relative(w+j,rd32(p+4*i++))) return 0;
            }
        }
        if (i!=end) return 0;
        int pair=!vertex && version<512 && coissue(p,i);
        if (!instruction(l,op,w,pair) || l->at>=sizeof l->text) {
            fprintf(stderr,"D3D9 shader %08x unsupported %08x word %u pc %08x\n",header,token,i-n-1,w_thread->site);
            return 0;
        }
    }
    return 0;
}

void n_forget(void)
{
    memset(memo,0,sizeof memo);
    n_fixed_close();
    for (u32 i=0;i<2*SLOTS;++i) {
        FF_DROP(cache[i].cs); ff_forget(&cache[i].gpu); free(cache[i].tokens); cache[i]=(Entry){0};
    }
}

/* SM1 texture instructions infer their sampler dimension at draw time. */
static void bound_dimensions(u32 p,u32 dims[8])
{
    for (u32 i=0;i<8 && rd16(p)<512;++i) {
        u32 type=nine.tex[i] ? n_obj(nine.tex[i])->type : 0;
        dims[i]=type==N_CUBE ? 3 : type==N_VTEX ? 4 : 0;
    }
}

static FFProgram *compile(u32 p,u32 size,int vertex,Lower *l,int draw)
{
    u8 *bytes=w_ptr(p,size,0);
    u32 hash=w_hash(2166136261u,bytes,size);
    /* Validation at creation must not depend on previous bindings. */
    u32 dims[8]={0};
    if (draw && !vertex) bound_dimensions(p,dims);
    u64 key=digest(digest(14695981039346656037ull,bytes,size),dims,sizeof dims);
    u32 home=(u32)(key^(key>>32)),slot=0;
    int hit=0;
    for (u32 i=0;i<SLOTS;++i) {
        slot=(u32)vertex*SLOTS+((home+i)&(SLOTS-1));
        Entry *candidate=cache+slot;
        if (!candidate->bytes) break;
        if (keys[slot]==key && candidate->bytes==size &&
            !memcmp(candidate->dimensions,dims,sizeof dims) && !memcmp(candidate->tokens,bytes,size)) {
            hit=1; break;
        }
    }
    Entry *e=cache+slot;
    if (!hit || (!vertex && g_scrub_pick_active && !e->gpu.pick)) {
        if (!l->at) {
            memset(l,0,sizeof *l);
            memcpy(l->dimensions,dims,sizeof dims);
            if (lower(l,p,vertex)!=size) return NULL;
        }
        if (!hit) {
            Entry next={0};
            next.tokens=malloc(size);
            if (!next.tokens || !ff_program(&next.gpu,l->text,vertex,0)) { free(next.tokens); return NULL; }
            FF_DROP(e->cs); ff_forget(&e->gpu); free(e->tokens);
            *e=next; keys[slot]=key;
            memcpy(e->dimensions,dims,sizeof dims);
            for (u32 i=0;i<48 && !vertex;++i) {
                char name[24];
                snprintf(name,sizeof name,"%s%u.Sample",i<16 ? "tex" : i<32 ? "cube" : "vol",i%16);
                if (strstr(l->text,name)) e->sampled|=1u<<i%16;
            }
            e->declared=l->declared; memcpy(e->semantic,l->semantic,sizeof e->semantic);
            memcpy(e->tokens,bytes,size); e->bytes=size; e->gpu.hash=hash;
        }
        if (!vertex && g_scrub_pick_active && !ff_program(&e->gpu,l->text,0,1)) return NULL;
    }
    return &e->gpu;
}

const u32 *n_semantics(const FFProgram *program)
{
    return ((const Entry *)program)->declared ? ((const Entry *)program)->semantic : NULL;
}

u32 n_sampled(const FFProgram *program) { return ((const Entry *)program)->sampled; }

FFProgram *n_program(WObject *o)
{
    static Lower lowered;
    int vertex=o->type==N_VS;
    u32 k=(u32)(o-w_objects),dims[8]={0};
    if (!vertex) bound_dimensions(o->data,dims);
    Entry *e=memo[k].entry;
    if (e && memo[k].va==o->va && keys[e-cache]==memo[k].key && !memcmp(e->dimensions,dims,sizeof dims) &&
        (vertex || !g_scrub_pick_active || e->gpu.pick)) return &e->gpu;
    lowered.at=0;
    memo[k].entry=e=(Entry *)compile(o->data,o->bytes,vertex,&lowered,1);
    if (!e) return NULL;
    memo[k].key=keys[e-cache]; memo[k].va=o->va;
    return &e->gpu;
}

ID3D11ComputeShader *n_compute(WObject *shader)
{
    Entry *e=(Entry *)n_program(shader);
    if (e && !e->cs) {
        Lower l={0};
        if (lower(&l,shader->data,1)==shader->bytes) e->cs=n_compile_process(l.text);
    }
    return e ? e->cs : NULL;
}

u32 n_shader(u32 type,u32 ptr,u32 out)
{
    if (!ptr || !out || (!g_gfx.dev && (!g_gfx.headless || !gfx_init()))) return BAD;
    Lower l={0};
    u32 bytes=lower(&l,ptr,type==N_VS);
    if (!bytes || !compile(ptr,bytes,type==N_VS,&l,0)) return BAD;
    u32 hr=n_allocate(type,bytes,out);
    if (!hr) memcpy(w_ptr(n_obj(rd32(out))->data,bytes,1),w_ptr(ptr,bytes,0),bytes);
    return hr;
}
