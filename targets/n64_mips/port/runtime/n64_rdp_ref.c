/* Scalar comparison path for captured display lists. Shares GBI and TMEM,
 * but rasterizes and evaluates the combiner without shaders or D3D. */
#include "n64_gbi.h"
#include "frame_capture.h"

typedef struct { float c[4]; } Color;
typedef struct { float x,y,z,q,u,v; Color shade; } Point;
static Color unpack(u32 word32) {
    Color out;
    for (int i=0;i<4;i++) out.c[i]=(float)((word32>>(24-i*8))&255)/255;
    return out;
}
static int coord(float s,int n,int wrap,int extent) {
    int x=(int)floorf(s);
    if (wrap&2) x=x<0?0:x>=extent?extent-1:x;
    int period=wrap&1?2*n:n;
    x%=period;
    if (x<0) x+=period;
    return x<n?x:period-x-1;
}
static Color texel(const Vertex *v,float u,float t) {
    int x=coord(u,(int)v->w,v->wrap&3,(int)(v->wrap>>4&4095));
    int y=coord(t,(int)v->h,v->wrap>>2&3,(int)(v->wrap>>16&4095));
    return unpack(frame.tex[v->base+(u32)y*v->w+(u32)x]);
}
enum { MONITOR=1, TARGET=2 };
/* Filtering is a presentation change. The monitor pass writes guest RAM,
 * so it must retain the same samples as existing replays and rollback. */
static int monitor;
/* RDP 3-point filter. Rectangles carry corner S/T; perspective triangles
 * shift to texel centers. G_TF_AVERAGE blends the quad at its midpoint. */
static Color sample_tile(const Vertex *v,float u,float t) {
    if (monitor==MONITOR || !(v->mode&(256|RECT_FILTER))) return texel(v,u,t);
    if (v->mode&256) { u-=0.5f; t-=0.5f; }
    float x=floorf(u),y=floorf(t);
    float du=u-x,dt=t-y;
    Color a=texel(v,x+1,y),b=texel(v,x,y+1);
    if ((v->mode&AVERAGE) && floorf(du*32)==16 && floorf(dt*32)==16) {
        Color c=texel(v,x,y),e=texel(v,x+1,y+1);
        for (int k=0;k<4;k++) c.c[k]=(a.c[k]+b.c[k]+c.c[k]+e.c[k])*0.25f;
        return c;
    }
    int upper=du+dt>1;
    Color c=upper?texel(v,x+1,y+1):texel(v,x,y);
    float wa=upper?1-dt:du,wb=upper?1-du:dt;
    for (int k=0;k<4;k++) c.c[k]=wa*a.c[k]+wb*b.c[k]+(1-wa-wb)*c.c[k];
    return c;
}
static Color combine(const Vertex *v,Color shade,float u,float t) {
    if (v->mode&64) return shade;
    Color texture=sample_tile(v,u,t);
    if ((v->mode&12)==8) return texture;
    Color src[16]={0};
    src[1]=src[2]=texture;
    src[3]=unpack(v->prim);
    src[4]=shade;
    src[5]=unpack(v->env);
    for (int k=0;k<4;k++) src[6].c[k]=1;
    u32 a=v->cc0,b=v->cc1;
    for (int i=(v->mode&12)==4?0:1;i<2;i++) {
        u32 ra=i?a>>5&15:a>>20&15,rb=i?b>>24&15:b>>28;
        u32 rc=i?a&31:a>>15&31,rdc=i?b>>6&7:b>>15&7;
        for (int k=0;k<3;k++) {
            float factor=rc<7?src[rc].c[k]:rc<13?src[rc-7].c[3]:0;
            src[0].c[k]=fminf(1,fmaxf(0,(src[ra].c[k]-src[rb].c[k])*factor+src[rdc].c[k]));
        }
        u32 aa=i?b>>21&7:a>>12&7,ab=i?b>>3&7:b>>12&7;
        u32 ac=i?b>>18&7:a>>9&7,ad=i?b&7:b>>9&7;
        src[0].c[3]=fminf(1,fmaxf(0,(src[aa].c[3]-src[ab].c[3])*src[ac].c[3]+src[ad].c[3]));
    }
    return src[0];
}
static float edge(const Point *p,const Point *q,float x,float y) {
    return (q->x-p->x)*(y-p->y)-(q->y-p->y)*(x-p->x);
}
static void triangle(const Vertex *v,int w,int h,float *z,u8 *rgba,const Scissor *clip) {
    Point p[3];
    float l=(float)w,r=0,t=(float)h,b=0;
    for (int j=0;j<3;j++) {
        if (!(v[j].p[3]>0)) return;
        p[j].q=1/v[j].p[3];
        p[j].x=(1+v[j].p[0]*p[j].q)*0.5f*(float)w;
        p[j].y=(1-v[j].p[1]*p[j].q)*0.5f*(float)h;
        if (monitor==MONITOR) {
            p[j].x=64+160*wide*v[j].p[0]*p[j].q+8;
            p[j].y=48-120*tall*v[j].p[1]*p[j].q;
        } else if (monitor==TARGET) {
            p[j].x=160*(1+v[j].p[0]*p[j].q);
            p[j].y=120*(1-v[j].p[1]*p[j].q);
        }
        p[j].z=v[j].p[2]*p[j].q;
        p[j].u=v[j].uv[0]; p[j].v=v[j].uv[1];
        p[j].shade=unpack(v[j].color);
        l=fminf(l,p[j].x); r=fmaxf(r,p[j].x);
        t=fminf(t,p[j].y); b=fmaxf(b,p[j].y);
    }
    float area=edge(p,p+1,p[2].x,p[2].y);
    if (fabsf(area)<0.0001f) return;
    if (monitor!=MONITOR) {
        Scissor bounds=monitor==TARGET?*clip:scissor_pixels(clip,(float)w,(float)h);
        l=fmaxf(l,bounds.left);
        r=fminf(r,bounds.right);
        t=fmaxf(t,bounds.top);
        b=fminf(b,bounds.bottom);
    }
    int xmax=(int)fminf((float)w,ceilf(r)),ymax=(int)fminf((float)h,ceilf(b));
    for (int y=(int)fmaxf(t,0);y<ymax;y++) for (int x=(int)fmaxf(l,0);x<xmax;x++) {
        float a=edge(p+1,p+2,(float)x+0.5f,(float)y+0.5f)/area;
        float d=edge(p+2,p,(float)x+0.5f,(float)y+0.5f)/area;
        float c=1-a-d;
        if (a<0 || d<0 || c<0) continue;
        int idx=y*w+x;
        float depth=a*p[0].z+d*p[1].z+c*p[2].z;
        if (v->mode&DEPTH_CLAMP) depth=fminf(fmaxf(depth,0),1);
        if (depth<0 || depth>1 || ((v->mode&1) && depth>z[idx])) continue;
        float fog=a*v[0].visibility+d*v[1].visibility+c*v[2].visibility;
        a*=p[0].q; d*=p[1].q; c*=p[2].q;
        float norm=1/(a+d+c);
#define LERP(f) ((a*p[0].f+d*p[1].f+c*p[2].f)*norm)
        Color shade;
        for (int k=0;k<4;k++) shade.c[k]=LERP(shade.c[k]);
        Color color=combine(v,shade,LERP(u),LERP(v));
#undef LERP
        if ((v->mode&32) && floorf(color.c[3]*255+0.5f)<(float)(v->mode>>16&255)) continue;
        if (v->mode&DEPTH_MASK) { z[idx]=0; continue; }
        if (v->mode&128) {
            Color tint=unpack(v->fog);
            for (int k=0;k<3;k++) color.c[k]+=(tint.c[k]-color.c[k])*fog;
        }
        if (v->mode&2) z[idx]=depth;
        float alpha=v->mode&16?color.c[3]:1;
        for (int k=0;k<3;k++) {
            u8 *q=rgba+4*idx+k;
            /* Near-plane clipping can extrapolate screen-space fog.
             * Match the UNORM target's clamp before alpha blending. */
            float channel=fminf(1,fmaxf(0,color.c[k]));
            *q=(u8)roundf(channel*255*alpha+*q*(1-alpha));
        }
        rgba[4*idx+3]=255;
    }
}
/* D3D clips crossing primitives before dividing by W. Interpolate the
 * attributes in homogeneous space, retaining the triangle's flat state. */
static Vertex intersect(const Vertex *a,const Vertex *b) {
    float t=a->p[2]/(a->p[2]-b->p[2]);
    Vertex v=*a;
    for (int i=0;i<4;i++) v.p[i]+=t*(b->p[i]-v.p[i]);
    v.p[2]=0;
    for (int i=0;i<2;i++) v.uv[i]+=t*(b->uv[i]-v.uv[i]);
    v.color=0;
    for (int i=0;i<32;i+=8) {
        float x=(float)(a->color>>i&255),y=(float)(b->color>>i&255);
        v.color|=(u32)roundf(x+t*(y-x))<<i;
    }
    if (v.p[3]>0) v.visibility+=t*b->p[3]/v.p[3]*(b->visibility-a->visibility);
    return v;
}
static void clipped(const Vertex *v,int w,int h,float *z,u8 *rgba) {
    const Scissor *clip=&frame.clip[(v-frame.v)/3];
    if (v[0].p[2]>=0 && v[1].p[2]>=0 && v[2].p[2]>=0) {
        triangle(v,w,h,z,rgba,clip);
        return;
    }
    Vertex poly[4];
    int count=0;
    for (int i=0;i<3;i++) {
        const Vertex *a=v+i,*b=v+(i+1)%3;
        if (a->p[2]>=0) poly[count++]=*a;
        if ((a->p[2]>=0)!=(b->p[2]>=0)) poly[count++]=intersect(a,b);
    }
    if (count>=3) triangle(poly,w,h,z,rgba,clip);
    if (count==4) {
        poly[1]=poly[0];
        triangle(poly+1,w,h,z,rgba,clip);
    }
}
/* The Stadium monitor is copied by guest code from six 64x32 regions
 * of the rotating color images. Rasterize only their union in native
 * coordinates before interpolation, even during silent rollback. */
void monitor_write(u32 image) {
    enum { X=88,Y=72,W=128,H=96 };
    static float z[W*H];
    static u8 rgba[W*H*4];
    u8 *dst=span(image,320*240*2);
    if (!dst) return;
    for (int i=0;i<W*H;i++) z[i]=1;
    memset(rgba,0,sizeof(rgba));
    monitor=MONITOR;
    for (u32 i=0;i+2<frame.count;i+=3) clipped(frame.v+i,W,H,z,rgba);
    monitor=0;
    for (int y=0;y<H;y++) for (int x=0;x<W;x++) {
        u8 *p=rgba+4*(y*W+x);
        u32 c=((p[0]&248u)<<8)|((p[1]&248u)<<3)|((p[2]&248u)>>2)|1;
        put16(dst+2*((y+Y)*320+x+X),(u16)c);
    }
}

/* RGBA16, RGBA32 and 8-bit color images. The buffer starts as the image's
 * current contents, so blending sees them and untouched pixels keep their
 * exact bits. */
void target_write(u32 first,u32 addr,u32 width,u32 size,u32 rows) {
    static float z[1024*1024];
    static u8 rgba[1024*1024*4];
    u32 bytes=size==3?4u:size==2?2u:1u;
    if (rows>1024) rows=1024;
    if (width>1024 || !rows) return;
    while (rows && !span(addr,width*rows*bytes)) rows--;
    u8 *image=span(addr,width*rows*bytes);
    if (!image || !rows) return;
    for (u32 i=0;i<width*rows;i++) {
        u8 *p=rgba+4*i,*q=image+bytes*i;
        z[i]=1;
        if (size==3) memcpy(p,q,4);
        else if (size==2) {
            u32 c=be16(q);
            for (int k=0;k<3;k++) {
                u32 five=c>>(11-5*k)&31;
                p[k]=(u8)(five<<3|five>>2);
            }
            p[3]=c&1?255:0;
        } else { p[0]=p[1]=p[2]=*q; p[3]=255; }
    }
    monitor=TARGET;
    for (u32 i=first;i+2<frame.count;i+=3) clipped(frame.v+i,(int)width,(int)rows,z,rgba);
    monitor=0;
    for (u32 i=0;i<width*rows;i++) {
        u8 *p=rgba+4*i,*q=image+bytes*i;
        if (size==3) memcpy(q,p,4);
        else if (size==2) put16(q,(u16)((p[0]>>3)<<11|(p[1]>>3)<<6|(p[2]>>3)<<1|(p[3]!=0)));
        else *q=p[0];
    }
}

int reference_png(const char *path,u32 w,u32 h) {
    if (w>8192 || h>8192) return 0;
    float *z=malloc(w*h*sizeof(float));
    u8 *rgba=calloc(w*h,4);
    int ok=0;
    if (z && rgba) {
        for (u32 i=0;i<w*h;i++) { z[i]=1; rgba[4*i+3]=255; }
        for (u32 i=0;i+2<frame.count;i+=3) clipped(frame.v+i,(int)w,(int)h,z,rgba);
        if (m.vi_reg[0]&VI_GAMMA) {
            for (u32 i=0;i<w*h;i++) for (int k=0;k<3;k++) {
                u8 *channel=rgba+4*i+k;
                *channel=(u8)(2*(int)sqrtf(64.0f*(*channel)));
            }
        }
        ok=fcap_write_png(path,w,h,rgba,w*4);
    }
    free(z); free(rgba);
    return ok;
}
