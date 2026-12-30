struct Vertex {
    float4 p;
    float2 uv;
    uint color,prim,env,cc0,cc1,mode;
    uint4 tile;
    uint fog;
    float visibility;
    float4 lim;
};
StructuredBuffer<Vertex> vertices : register(t0);
StructuredBuffer<uint> texels : register(t1);
struct Varying {
    float4 p : SV_POSITION;
    float2 uv : TEXCOORD0;
    float4 shade : COLOR;
    nointerpolation uint4 tile : TEXCOORD1;
    nointerpolation uint4 params : TEXCOORD2;
    nointerpolation uint mode : TEXCOORD3;
    nointerpolation uint fog : TEXCOORD4;
    noperspective float visibility : TEXCOORD5;
    nointerpolation float4 lim : TEXCOORD6;
};
float4 rgba(uint c) { return float4(c>>24,c>>16&255,c>>8&255,c&255)/255.0; }
Varying vs_main(uint i : SV_VertexID) {
    Vertex v=vertices[i];
    Varying o;
    o.p=v.p;
    o.uv=v.uv;
    o.shade=rgba(v.color);
    o.tile=v.tile;
    o.params=uint4(v.prim,v.env,v.cc0,v.cc1);
    o.mode=v.mode;
    o.fog=v.fog;
    o.visibility=v.visibility;
    o.lim=v.lim;
    return o;
}
int coord(int x,int size,uint mode,int extent) {
    if (mode&2) x=clamp(x,0,extent-1);
    int n=(mode&1)?2*size:size;
    int r=x%n;
    if (r<0) r+=n;
    return r<size?r:n-r-1;
}
float4 fetch(uint4 t,int2 uv) {
    int x=coord(uv.x,t.y,t.w&3,t.w>>4&4095);
    int y=coord(uv.y,t.z,t.w>>2&3,t.w>>16&4095);
    return rgba(texels[t.x+y*t.y+x]);
}
// The RDP interpolates on one of the two triangles of a texel quad.
// G_TF_AVERAGE blends all four texels at the quad's midpoint.
float4 filtered(uint4 tile,float2 p,bool average) {
    int2 xy=int2(floor(p));
    float2 f=p-floor(p);
    if (average && all(floor(f*32)==16))
        return (fetch(tile,xy)+fetch(tile,xy+int2(1,0))+
                fetch(tile,xy+int2(0,1))+fetch(tile,xy+1))*0.25;
    int stepDir=1;
    if (f.x+f.y>1) { xy+=1; f=1-f; stepDir=-1; }
    float4 a=fetch(tile,xy);
    float4 b=fetch(tile,xy+int2(stepDir,0));
    float4 c=fetch(tile,xy+int2(0,stepDir));
    return a+(b-a)*f.x+(c-a)*f.y;
}
float3 color(uint index,float4 c,float4 t,float4 p,float4 s,float4 e) {
    if (index==0) return c.rgb;
    if (index==1 || index==2) return t.rgb;
    if (index==3) return p.rgb;
    if (index==4) return s.rgb;
    if (index==5) return e.rgb;
    return index==6?1:0;
}
float alpha(uint index,float4 c,float4 t,float4 p,float4 s,float4 e) {
    if (index==0) return c.a;
    if (index==1 || index==2) return t.a;
    if (index==3) return p.a;
    if (index==4) return s.a;
    if (index==5) return e.a;
    return index==6?1:0;
}
float4 combine(float4 c,float4 t,float4 p,float4 s,float4 e,uint4 rgb,uint4 a) {
    float3 mul=rgb.z<7?color(rgb.z,c,t,p,s,e):alpha(rgb.z-7,c,t,p,s,e);
    if (rgb.z>=13) mul=0;
    float3 outC=(color(rgb.x,c,t,p,s,e)-color(rgb.y,c,t,p,s,e))*mul+color(rgb.w,c,t,p,s,e);
    float outA=(alpha(a.x,c,t,p,s,e)-alpha(a.y,c,t,p,s,e))*alpha(a.z,c,t,p,s,e)+alpha(a.w,c,t,p,s,e);
    return saturate(float4(outC,outA));
}
float4 ps_main(Varying i) : SV_TARGET {
    if (i.mode&64) return i.shade;
    float4 t;
    // Rectangles (1024) carry corner S/T; triangles sample at texel centers.
    // RECT_LIMIT (8192): no further out than the console samples.
    [branch] if (i.mode&8192) t=filtered(i.tile,clamp(i.uv,i.lim.xy,i.lim.zw),(i.mode&2048)!=0);
    else if (i.mode&1280) t=filtered(i.tile,(i.mode&1024)?i.uv:i.uv-0.5,(i.mode&2048)!=0);
    else t=fetch(i.tile,int2(floor(i.uv)));
    float4 s=i.shade,p=rgba(i.params.x),e=rgba(i.params.y);
    uint x=i.params.z,y=i.params.w;
    float4 c=0;
    if ((i.mode&12)==4) {
        c=combine(c,t,p,s,e,uint4(x>>20&15,y>>28,x>>15&31,y>>15&7),
            uint4(x>>12&7,y>>12&7,x>>9&7,y>>9&7));
    }
    c=combine(c,t,p,s,e,uint4(x>>5&15,y>>24&15,x&31,y>>6&7),
        uint4(y>>21&7,y>>3&7,y>>18&7,y&7));
    if ((i.mode&12)==8) c=t;
    if (i.mode&32) clip(floor(c.a*255+0.5)-float(i.mode>>16&255));
    if (i.mode&128) c.rgb=lerp(c.rgb,rgba(i.fog).rgb,i.visibility);
    if (!(i.mode&16)) c.a=1;
    return c;
}
