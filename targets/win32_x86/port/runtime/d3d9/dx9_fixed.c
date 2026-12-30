/* D3D9 has eight stages. Retain the common lighting vertex path and use
 * a private pixel constant bank so TSS changes don't recompile shaders or
 * overwrite the guest's programmable constants. */
#include "dx9.h"

static FFProgram fixed,extended;

#define SAMPLE(i) \
    "if(st[" #i "].color.x>1){" \
    "float4 t=tex" #i ".Sample(samp" #i ",uv9(px," #i "));" \
    "cascade(st[" #i "],px,t,c,tmp);}\n"
#define DECL(i) "Texture2D tex" #i ":register(t" #i ");SamplerState samp" #i ":register(s" #i ");\n"
static const char text[]=
    "\nstruct Stage{uint4 color,alpha,flags;float4 value;};\n"
    "cbuffer Stages:register(b1){Stage st[8];row_major float4x4 transform9[8];uint4 flags9[8];float4 edge9;};\n"
    "float2 uv9(Pixel p,int k){float4 v=p.coords[st[k].flags.x];uint f=flags9[k].x;"
    "if(flags9[k].y)v.xy=clamp(v.xy,edge9.xy,edge9.zw);"
    "if(!f)return v.xy;float4 q=mul(float4(v.xy,1,0),transform9[k]);"
    "return (f&256)?q.xy/q[clamp(int(f&255)-1,0,3)]:q.xy;}\n"
    DECL(2) DECL(3) DECL(4) DECL(5) DECL(6) DECL(7)
    N_VISIBILITY
    "float4 readArg(uint a,Pixel p,float4 t,float4 c,float4 tmp,float4 k){"
    "uint i=a&15; float4 v=i==0?p.diffuse:i==1?c:i==2?t:i==3?factor:i==4?p.specular:i==5?tmp:k;"
    "if(a&16)v=1-v;return (a&32)?v.aaaa:v;}\n"
    "float4 evaluate(uint4 op,Pixel p,float4 t,float4 c,float4 tmp,float4 k){"
    "float4 a=readArg(op.y,p,t,c,tmp,k),b=readArg(op.z,p,t,c,tmp,k),d=readArg(op.w,p,t,c,tmp,k);"
    "switch(op.x){case 2:return a;case 3:return b;case 4:return a*b;case 5:return 2*a*b;"
    "case 6:return 4*a*b;case 7:return a+b;case 8:return a+b-.5;case 9:return 2*(a+b-.5);"
    "case 10:return a-b;case 11:return a+b-a*b;case 12:return lerp(b,a,p.diffuse.a);"
    "case 13:return lerp(b,a,t.a);case 14:return lerp(b,a,factor.a);case 15:return a+b*(1-t.a);"
    "case 16:return lerp(b,a,c.a);case 18:return a+b*a.a;case 19:return a*b+a.a;"
    "case 20:return a+b*(1-a.a);case 21:return (1-a)*b+a.a;"
    "case 24:return dot(2*a.rgb-1,2*b.rgb-1);case 25:return a*b+d;case 26:return lerp(b,a,d);"
    "default:return c;}}\n"
    "void cascade(Stage s,Pixel p,float4 t,inout float4 c,inout float4 tmp){"
    "float4 v=saturate(float4(evaluate(s.color,p,t,c,tmp,s.value).rgb,evaluate(s.alpha,p,t,c,tmp,s.value).a));"
    "if(s.flags.y==5)tmp=v;else c=v;}\n"
    "#ifdef PICK_PASS\n[earlydepthstencil] void program(Pixel px){\n#else\n"
    "float4 program(Pixel px,out float4 id:SV_Target1):SV_Target{id=tag9;id.z=px.p.z;\n#endif\nscissorTest(px.p);float4 c=px.diffuse,tmp=0;\n"
    SAMPLE(0) SAMPLE(1) SAMPLE(2) SAMPLE(3) SAMPLE(4) SAMPLE(5) SAMPLE(6) SAMPLE(7)
    "if(alphaTest.x&&!compare(alphaTest.y,(uint)(saturate(c.a)*255+.5),alphaTest.z))discard;"
    "if(st[0].flags.w)c.rgb=saturate(c.rgb+px.specular.rgb);"
    "if(fog.x)c.rgb=lerp(fogColor.rgb,c.rgb,n_visibility(px,st[0].flags.z));\n"
    "#ifdef PICK_PASS\nscrub_pick_write(px.p,c.a);\n#else\nreturn c;\n#endif\n}\n";

void n_fixed_close(void) { ff_forget(&fixed); ff_forget(&extended); }

/* The common packed vertex carries two float2 UVs. For larger declarations
 * invoke the same lighting/transform function with unpacked registers and
 * retain the full texture coordinates for both pixel paths. */
FFProgram *n_fixed_vertex(void)
{
    static const char source[]=
        N_RASTER N_CLIP
        "\nPixel program(float4 v[16]:TEXCOORD0,out float4 ca:SV_ClipDistance0,out float2 cb:SV_ClipDistance1){Vertex a;"
        "a.p=v[0];a.n=v[1].xyz;a.diffuse=v[2].bgra;a.specular=v[3].bgra;"
        "a.uv=float4(v[4].xy,v[5].xy);Pixel o=vs_main(a);clip9(mul(a.p,world),ca,cb);"
        "[unroll]for(int i=0;i<8;++i)o.coords[i]=v[4+i];return o;}\n";
    if (!extended.vs && !ff_program(&extended,source,1,0)) return NULL;
    extended.hash=w_hash(2166136261u,source,sizeof source-1);
    return &extended;
}

/* Stages up to the first disabled one that read their texture. */
u32 n_fixed_sampled(void)
{
    u32 mask=0;
    for (u32 k=0;k<8 && nine.ff.stage[k][1]>1;++k) {
        const u32 *t=nine.ff.stage[k];
        static const u8 args[]={2,3,26,5,6,27};
        int used=t[1]==13 || t[1]==15 || t[4]==13 || t[4]==15;
        for (u32 i=0;i<sizeof args;++i) used|=(t[args[i]]&15)==2;
        mask|=(u32)used<<k;
    }
    return mask;
}

FFProgram *n_fixed(FFRegisters *regs)
{
    if (!fixed.ps && !ff_program(&fixed,text,0,0)) return NULL;
    if (g_scrub_pick_active && !fixed.pick && !ff_program(&fixed,text,0,1)) return NULL;
    memset(regs->c,0,73*16);
    memcpy(regs->c+32,nine.transform,sizeof nine.transform);
    for (u32 k=0;k<8;++k) {
        const u32 *t=nine.ff.stage[k];
        if (t[1]<=1 || (!nine.tex[k] && (t[2]&15)==2 && t[1]!=3)) break;
        if (t[1]>26 || (t[1]>=22 && t[1]<=23) || t[1]==17 || t[11]>=8) return NULL;
        u32 data[]={t[1],t[2],t[3],t[26],t[4],t[5],t[6],t[27],t[11],t[28]};
        memcpy(regs->c[k*4],data,sizeof data);
        if (!nine.vs) memcpy(regs->c[64+k],t+24,4);
        float *v=regs->c[k*4+3];
        for (u32 i=0;i<4;++i) v[i]=((t[32]>>(i==3 ? 24 : 16-8*i))&255)/255.f;
    }
    memcpy(&regs->c[2][2],&nine.ff.rs[35],4);
    memcpy(&regs->c[2][3],&nine.ff.rs[29],4);
    if (g_scrub_pick_active) fixed.hash=w_hash(2166136261u,regs->c,72*16);
    return &fixed;
}
