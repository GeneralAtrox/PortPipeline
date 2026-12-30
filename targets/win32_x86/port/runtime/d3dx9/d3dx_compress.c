/* D3DX compresses when a loaded surface is DXT1, DXT3 or DXT5. Games bake
 * character textures that way. Endpoints follow the block's principal axis
 * and are refined once by least squares. The result is deterministic. */
#include "d3d9/dx9.h"
#include "dxmath.h"
#include <math.h>

typedef struct { u16 end[2]; u32 bits; float error; } Fit;

static void channels(u32 c,float v[3])
{
    v[0]=(float)((c>>16)&255); v[1]=(float)((c>>8)&255); v[2]=(float)(c&255);
}

static u32 level(float v,u32 top)
{
    return !(v>0) ? 0 : v>=255 ? top : (u32)(v*(float)top/255.f+.5f);
}

static u16 rgb565(const float v[3])
{
    return (u16)(level(v[0],31)<<11|level(v[1],63)<<5|level(v[2],31));
}

static void rgb888(u16 c,float v[3])
{
    u32 r=c>>11,g=(c>>5)&63,b=c&31;
    v[0]=(float)(r<<3|r>>2); v[1]=(float)(g<<2|g>>4); v[2]=(float)(b<<3|b>>2);
}

/* mask holds the opaque pixels. Three-colour blocks keep index 3 clear. */
static Fit fit(const float p[16][3],u32 mask,int three,u16 a,u16 b)
{
    if (three ? a>b : a<b) { u16 t=a; a=b; b=t; }
    Fit f={{a,b},0,0};
    float v[4][3];
    u32 n=a==b ? 1 : three ? 3 : 4;
    rgb888(a,v[0]); rgb888(b,v[1]);
    for (u32 k=0;k<3;++k) {
        v[2][k]=three ? (v[0][k]+v[1][k])/2 : (2*v[0][k]+v[1][k])/3;
        v[3][k]=(v[0][k]+2*v[1][k])/3;
    }
    for (u32 i=0;i<16;++i) {
        if (!(mask>>i&1)) { f.bits|=3u<<(2*i); continue; }
        float best=1e30f;
        u32 pick=0;
        for (u32 j=0;j<n;++j) {
            float x=p[i][0]-v[j][0],y=p[i][1]-v[j][1],z=p[i][2]-v[j][2],d=x*x+y*y+z*z;
            if (d<best) { best=d; pick=j; }
        }
        f.bits|=pick<<(2*i); f.error+=best;
    }
    return f;
}

static Fit refine(const float p[16][3],u32 mask,int three,Fit f)
{
    static const float weights[2][4]={{1,0,.6666667f,.3333333f},{1,0,.5f,0}};
    float aa=0,bb=0,ab=0,ax[3]={0},bx[3]={0},a[3],b[3];
    for (u32 i=0;i<16;++i) if (mask>>i&1) {
        float w=weights[three][f.bits>>(2*i)&3],q=1-w;
        aa+=w*w; bb+=q*q; ab+=w*q;
        for (u32 k=0;k<3;++k) { ax[k]+=w*p[i][k]; bx[k]+=q*p[i][k]; }
    }
    float det=aa*bb-ab*ab;
    if (det<1e-4f) return f;
    for (u32 k=0;k<3;++k) {
        a[k]=(ax[k]*bb-bx[k]*ab)/det;
        b[k]=(bx[k]*aa-ax[k]*ab)/det;
    }
    Fit g=fit(p,mask,three,rgb565(a),rgb565(b));
    return g.error<f.error ? g : f;
}

static void color_block(const u32 pixels[16],u32 mask,int three,u8 *out)
{
    float p[16][3],mean[3]={0},cov[6]={0},axis[3]={1,1,1},lo=1e30f,hi=-1e30f,a[3],b[3];
    u32 n=0;
    for (u32 i=0;i<16;++i) {
        channels(pixels[i],p[i]);
        if (!(mask>>i&1)) continue;
        for (u32 k=0;k<3;++k) mean[k]+=p[i][k];
        ++n;
    }
    for (u32 k=0;n && k<3;++k) mean[k]/=(float)n;
    for (u32 i=0;i<16;++i) if (mask>>i&1) {
        float d[3]={p[i][0]-mean[0],p[i][1]-mean[1],p[i][2]-mean[2]};
        for (u32 k=0;k<3;++k) { cov[k]+=d[k]*d[k]; cov[3+k]+=d[k]*d[(k+1)%3]; }
    }
    for (u32 round=0;round<6;++round) {
        float x=axis[0],y=axis[1],z=axis[2],top=0;
        axis[0]=cov[0]*x+cov[3]*y+cov[5]*z;
        axis[1]=cov[3]*x+cov[1]*y+cov[4]*z;
        axis[2]=cov[5]*x+cov[4]*y+cov[2]*z;
        for (u32 k=0;k<3;++k) if (fabsf(axis[k])>top) top=fabsf(axis[k]);
        if (!(top>0)) break;
        for (u32 k=0;k<3;++k) axis[k]/=top;
    }
    float size=axis[0]*axis[0]+axis[1]*axis[1]+axis[2]*axis[2];
    for (u32 i=0;i<16;++i) if (mask>>i&1) {
        float t=0;
        for (u32 k=0;k<3;++k) t+=(p[i][k]-mean[k])*axis[k];
        if (t<lo) lo=t;
        if (t>hi) hi=t;
    }
    if (!n || !(size>0)) lo=hi=0;
    else { lo/=size; hi/=size; }
    for (u32 k=0;k<3;++k) { a[k]=mean[k]+hi*axis[k]; b[k]=mean[k]+lo*axis[k]; }
    Fit f=refine(p,mask,three,fit(p,mask,three,rgb565(a),rgb565(b)));
    memcpy(out,f.end,4); memcpy(out+4,&f.bits,4);
}

static void alpha_block(const u32 pixels[16],u32 bc,u8 *out)
{
    u64 bits=0;
    if (bc==3) {
        for (u32 i=0;i<16;++i) bits|=(u64)(((pixels[i]>>24)*15+127)/255)<<(4*i);
        memcpy(out,&bits,8);
        return;
    }
    u32 lo=255,hi=0;
    for (u32 i=0;i<16;++i) {
        u32 a=pixels[i]>>24;
        if (a<lo) lo=a;
        if (a>hi) hi=a;
    }
    for (u32 i=0;hi>lo && i<16;++i) {
        u32 step=(((pixels[i]>>24)-lo)*14+hi-lo)/(2*(hi-lo)); /* 0 is lo, 7 is hi */
        bits|=(u64)(step==7 ? 0 : step ? 8-step : 1)<<(16+3*i);
    }
    bits|=hi|lo<<8;
    memcpy(out,&bits,8);
}

void x_compress(Image9 m,u32 data,const u32 *argb)
{
    u32 bc=n_bc(m.format);
    u8 *out=w_ptr(data,n_slice(m)*m.d,1);
    for (u32 z=0;z<m.d;++z) for (u32 y=0;y<m.h;y+=4) for (u32 x=0;x<m.w;x+=4) {
        u32 pixels[16],mask=0;
        for (u32 i=0;i<16;++i) {
            u32 px=x+i%4<m.w ? x+i%4 : m.w-1,py=y+i/4<m.h ? y+i/4 : m.h-1;
            pixels[i]=argb[((size_t)z*m.h+py)*m.w+px];
            if (bc!=1 || pixels[i]>>31) mask|=1u<<i;
        }
        if (bc!=1) { alpha_block(pixels,bc,out); out+=8; }
        color_block(pixels,mask,mask!=65535,out); out+=8;
    }
}
