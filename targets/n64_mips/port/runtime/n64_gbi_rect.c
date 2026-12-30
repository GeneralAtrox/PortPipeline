#include "n64_gbi_state.h"
#include "present.h"
/* Narrower full-screen images (Banjo-Kazooie draws 292x216) fill the screen
 * through the VI scaler. Map their pixels to the 320x240 grid the shaders
 * expect. Smaller targets are offscreen renders (Pokemon Stadium's model
 * portraits) and keep one guest pixel per 320x240 pixel. */
u32 image_last;
void image_scale(u32 last) {
    image_last=last;
    u32 lines=(m.vi_reg[13]&4095)*240/1024;
    if (last<255 || last>=319) return;
    g.pixel=320.0f/(float)(last+1);
    g.py=lines>=120 && lines<=480 ? 240.0f/(float)lines : g.pixel;
}
/* A filtered rectangle's S/T, limited to what the console's own pixels sample.
 * Drawn finer, the outer pixels fall up to half a console pixel nearer the edge
 * and blend in what lies beside the art in TMEM. v: the six vertices emitted for
 * w x h console pixels, S/T already in the tile. A span of the whole texture is
 * tiled art and stays, as does every picture up to the 640x480 the checks use. */
static void rect_limit(Vertex *v,float w,float h) {
    if (!(v->mode&RECT_FILTER) || g_gfx.draw_h<=480 || w<1 || h<1) return;
    const float size[2]={(float)v->w,(float)v->h};
    float lim[4];
    for (int i=0;i<2;i++) {
        /* The first triangle has the top-left, top-right and bottom-left
         * corners; S follows one screen axis and T the other. */
        float a=v[0].uv[i],across=v[1].uv[i]-a,down=v[2].uv[i]-a;
        float span=across!=0?across:down,step=0.5f*span/(across!=0?w:h);
        if (fabsf(span)>=size[i]) return;
        lim[i]=fminf(a+step,a+span-step);
        lim[i+2]=fmaxf(a+step,a+span-step);
    }
    for (int i=0;i<6;i++) {
        v[i].mode|=RECT_LIMIT;
        memcpy(v[i].lim,lim,sizeof(lim));
    }
}
void rectangle(u32 a,u32 b,u32 st,u32 delta) {
    int fill=(a>>24)==0xf6;
    if (g.image==g.depth) return;
    u32 cycle=g.other[1]>>20&3;
    /* 10.2 edges. One/two-cycle mode writes every pixel a quarter-pixel
     * sample reaches, so fractional edges round outward. FILL and COPY
     * also include the lower-right pixel. */
    float x0=(float)(b>>12&4095)/4,y0=(float)(b&4095)/4;
    float x=floorf(x0),y=floorf(y0);
    float r=(float)(a>>12&4095)/4,d=(float)(a&4095)/4;
    r=cycle>=2?floorf(r)+1:ceilf(r);
    d=cycle>=2?floorf(d)+1:ceilf(d);
    float ds=(float)(s16)(delta>>16)/(cycle==2?4096:1024),dt=(float)(s16)delta/1024;
    float s=(float)(s16)(st>>16)/32,t=(float)(s16)st/32;
    /* The RDP steps S/T from each pixel's top-left corner. The bilinear
     * filter blends only when a step or origin is fractional; centre those
     * on the corner value. Other sprites keep whole texels at any output
     * size: each pixel spans [s, s+|ds|), so mirrored sprites (negative
     * DsDx) read the RDP's texel instead of the one past their edge. */
    g.blend=cycle<2 && (g.other[1]>>12&3)>=2 &&
        (fabsf(ds)!=1 || fabsf(dt)!=1 || s!=floorf(s) || t!=floorf(t));
    float su=g.blend?0.5f*ds:fminf(ds,0),sv=g.blend?0.5f*dt:fminf(dt,0);
    Vertex v={0};
    v.p[3]=1;
    /* TEXRECT has no vertex shade. Never feed the last depth clear's
     * fill color to a shade-only combiner (e.g. overscan mattes). */
    v.color=fill ?
        ((g.fill&0xf800)<<16)|((g.fill&0x7c0)<<13)|((g.fill&62)<<10)|255 : 255;
    /* Shade-only overscan bars use inclusive outer coordinates. */
    if (!fill && !g.textured && cycle==1 && (g.cc[1]&0x1ff)==0x38 && g.pixel==g.py &&
        ((r-x>=319 && d-y<=20) || (d-y>=210 && r-x<=12))) {
        if (y==1) y=0;
        if (r==319) r=320;
    }
    int cover=x*g.pixel<=8 && y*g.py<=8 && r*g.pixel>=312 && d*g.py>=232;
    static const int corners[]={0,1,2,1,3,2};
    u32 first=frame.count;
    for (int i=0;i<6;i++) {
        int j=corners[i];
        float px=j&1?r:x,py=j&2?d:y;
        v.p[0]=px*g.pixel/160-1;
        v.p[1]=1-py*g.py/120;
        if (wide>1 && cover) {
            v.p[0]=j&1?wide:-wide;
            v.p[1]=j&2?-1.0f:1.0f;
            if (!fill) { px=(160+160*v.p[0])/g.pixel; py=(120-120*v.p[1])/g.py; }
        } else if (x==0 && r*g.pixel>=319 && (fill || !g.textured)) v.p[0]*=wide;
        else if (y*g.py<=8 && d*g.py>=220 && (r-x)*g.pixel<=12) {
            if (x==0) v.p[0]-=wide-1;
            if (r*g.pixel>=319) v.p[0]+=wide-1;
        }
        int flip=(a>>24)==0xe5;
        v.uv[0]=s+(flip?py-y0:px-x0)*ds-su;
        v.uv[1]=t+(flip?px-x0:py-y0)*dt-sv;
        emit(v,fill?(cycle==3?2:3):1,b>>24&7,0);
    }
    if (!fill && frame.count==first+6 && !(wide>1 && cover)) rect_limit(frame.v+first,r-x,d-y);
}
/* S2DEX2 BG_COPY / BG_1CYC (uObjBg): an RDRAM image drawn into a screen
 * frame, unscaled or stepped by scaleW/scaleH (u5.10 texels per pixel). */
void bg_draw(u32 obj,int scaled) {
    const u8 *o=span(obj,40);
    if (!o) return;
    u32 ix=be16(o),iw=be16(o+2)>>2,ih=be16(o+10)>>2,iy=be16(o+8);
    float fx=(float)(s16)be16(o+4)/4,fw=(float)be16(o+6)/4;
    float fy=(float)(s16)be16(o+12)/4,fh=(float)be16(o+14)/4;
    u32 fmt=o[22],siz=o[23];
    float sx=scaled?(float)be16(o+28)/1024:1,sy=scaled?(float)be16(o+30)/1024:1;
    const u8 *img=span(physical(be32(o+16)),iw*ih<<siz>>1);
    if (!img || !iw || !ih || fmt || siz<2 || frame.used+iw*ih>MAX_TEXELS) return;
    Vertex v={0};
    v.base=frame.used; v.w=iw; v.h=ih; v.color=255; v.p[3]=1;
    for (u32 i=0;i<iw*ih;i++)
        frame.tex[frame.used++]=siz==3?be32(img+4*i):rgba16(be16(img+2*i));
    static const int corners[]={0,1,2,1,3,2};
    for (int i=0;i<6;i++) {
        int j=corners[i];
        float px=j&1?fx+fw:fx,py=j&2?fy+fh:fy;
        v.p[0]=px*g.pixel/160-1;
        v.p[1]=1-py*g.py/120;
        v.uv[0]=(float)ix/32+(px-fx)*sx;
        v.uv[1]=(float)iy/32+(py-fy)*sy;
        emit(v,4,0,0);
    }
}
