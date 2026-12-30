struct Light {
    float4 pos,dir,color,ambient,att;
};
cbuffer Fixed : register(b0) {
    row_major float4x4 world,view,projection,normalMatrix;
    float4 vp,depthFog,matDiffuse,matAmbient,emissive,ambient,fogColor,factor;
    uint4 mode,alphaTest,fog;
    uint4 colorOp[2],alphaOp[2];
    Light lights[8];
};
struct Vertex {
    float4 p:POSITION;
    float3 n:NORMAL;
    float4 diffuse:COLOR0;
    float4 specular:COLOR1;
    float4 uv:TEXCOORD;
};
struct Pixel {
    float4 p:SV_Position;
    float4 diffuse:COLOR0;
    float4 uv:TEXCOORD0;
    float visibility:TEXCOORD1;
    float4 specular:COLOR1;
    float4 coords[8]:TEXCOORD2;
};

Pixel vs_main(Vertex v) {
    Pixel o=(Pixel)0;
    o.coords[0]=float4(v.uv.xy,0,1);
    o.coords[1]=float4(v.uv.zw,0,1);
    o.specular=v.specular.bgra;
    o.uv=v.uv;
    o.diffuse=v.diffuse.bgra;
    o.visibility=1;
    if (mode.x) {
        float2 xy=(v.p.xy+0.5-vp.xy)/vp.zw;
        float z=(v.p.z-depthFog.x)/max(1e-10,depthFog.y-depthFog.x);
        o.p=float4(xy*float2(2,-2)+float2(-1,1),z,1)/v.p.w;
        if (fog.x) o.visibility=v.specular.a;
    } else {
        float4 p=mul(v.p,world);
        float4 eye=mul(p,view);
        o.p=mul(eye,projection);
        if (mode.y) {
            float3 n=normalize(mul(float4(v.n,0),normalMatrix).xyz);
            float4 m=mode.z ? o.diffuse : matDiffuse;
            float3 sum=emissive.rgb+matAmbient.rgb*ambient.rgb;
            [unroll] for(int i=0;i<8;i++) {
                Light l=lights[i];
                if (l.pos.w==0) continue;
                float3 delta=l.pos.xyz-p.xyz;
                float dist=length(delta);
                float3 L=l.pos.w==3 ? normalize(-l.dir.xyz) : delta/max(0.00001,dist);
                float atten=l.pos.w==3 ? 1 : dist>l.dir.w ? 0 :
                    rcp(max(0.00001,dot(l.att.xyz,float3(1,dist,dist*dist))));
                sum+=atten*(matAmbient.rgb*l.ambient.rgb+m.rgb*l.color.rgb*saturate(dot(n,L)));
            }
            o.diffuse=float4(saturate(sum),m.a);
        }
        if (fog.x) {
            float dist=fog.z ? length(eye.xyz) : abs(eye.z);
            float t=dist*asfloat(fog.w);
            o.visibility=fog.y==1 ? exp(-t) : fog.y==2 ? exp(-t*t) :
                fog.y==3 ? saturate((depthFog.w-dist)/(depthFog.w-depthFog.z)) : 1;
        }
    }
    return o;
}

Texture2D tex0:register(t0),tex1:register(t1);
SamplerState samp0:register(s0),samp1:register(s1);

float4 arg(uint a,float4 dif,float4 cur,float4 tex) {
    uint k=a&15;
    float4 v=k==0 ? dif : k==1 ? cur : k==2 ? tex : factor;
    if (a&16) v=1-v;
    return (a&32) ? v.aaaa : v;
}
float4 combine(uint4 op,float4 dif,float4 cur,float4 tex) {
    float4 a=arg(op.y,dif,cur,tex),b=arg(op.z,dif,cur,tex);
    switch(op.x) {
    case 2: return a;
    case 3: return b;
    case 4: return a*b;
    case 5: return 2*a*b;
    case 6: return 4*a*b;
    case 7: return a+b;
    case 8: return a+b-0.5;
    case 9: return 2*(a+b-0.5);
    case 10: return a-b;
    case 11: return a+b-a*b;
    case 12: return lerp(b,a,dif.a);
    case 13: return lerp(b,a,tex.a);
    case 14: return lerp(b,a,factor.a);
    case 15: return a+b*(1-tex.a);
    case 16: return lerp(b,a,cur.a);
    default: return cur;
    }
}
bool compare(uint f,uint a,uint b) {
    return f==8 || (f==2 && a<b) || (f==3 && a==b) || (f==4 && a<=b)
        || (f==5 && a>b) || (f==6 && a!=b) || (f==7 && a>=b);
}
#ifdef PICK_PASS
[earlydepthstencil]
void ps_main(Pixel i) {
#else
float4 ps_main(Pixel i):SV_Target {
#endif
    float4 c=i.diffuse;
    float4 t0=tex0.Sample(samp0,colorOp[0].w ? i.uv.zw : i.uv.xy);
    float4 t1=tex1.Sample(samp1,colorOp[1].w ? i.uv.zw : i.uv.xy);
    [unroll] for (int k=0;k<2;k++) {
        if (colorOp[k].x<=1) break;
        float4 t=k ? t1 : t0;
        c=saturate(float4(combine(colorOp[k],i.diffuse,c,t).rgb,combine(alphaOp[k],i.diffuse,c,t).a));
    }
    if (alphaTest.x && !compare(alphaTest.y,(uint)(c.a*255+0.5),alphaTest.z)) discard;
    if (fog.x) c.rgb=lerp(fogColor.rgb,c.rgb,i.visibility);
#ifdef PICK_PASS
    scrub_pick_write(i.p,c.a);
#else
    return c;
#endif
}
