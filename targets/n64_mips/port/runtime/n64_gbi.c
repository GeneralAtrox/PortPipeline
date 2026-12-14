#include "n64_gbi.h"
#include "cart.h"

Frame frame;
int f3dex,render=1,quiet_step;
typedef struct { float mat[4][4]; } Matrix;
typedef struct {
    Matrix model[32],proj;
    u32 top,seg[16],geom,lights,other[2],cc[2],env,prim,fill,depth,image,tile;
    float scale[2],viewport[4],pixel;
    Scissor clip;
    u32 fog,factors,half;
    u8 light[9][16];
    Vertex v[64];
    u32 source[64];
    Tmem t;
    int textured,blend;
} Gbi;
static Gbi g;

static u32 physical(u32 p) { return (g.seg[p>>24&15]+(p&0xffffff))&0xffffff; }
static void transform(float *dst,const float *v,const Matrix *mat) {
    for (int j=0;j<4;j++) {
        dst[j]=0;
        for (int i=0;i<4;i++) dst[j]+=v[i]*mat->mat[i][j];
    }
}
static void matrix(u32 flags,u32 addr) {
    u8 *p=span(addr,64);
    Matrix mat;
    if (!p) return;
    for (int i=0;i<16;i++)
        mat.mat[i/4][i%4]=(float)(s16)be16(p+2*i)+(float)be16(p+32+2*i)/65536;
    if ((flags&4) && g.top<31) { g.model[g.top+1]=g.model[g.top]; g.top++; }
    Matrix *dest=flags&1?&g.proj:&g.model[g.top];
    if (flags&2) *dest=mat;
    else {
        Matrix old=*dest;
        for (int i=0;i<4;i++) transform(dest->mat[i],mat.mat[i],&old);
    }
}
static void vertex(Vertex *out,u8 *p) {
    float local[4],eye[4];
    for (int i=0;i<3;i++) local[i]=(float)(s16)be16(p+i*2);
    local[3]=1;
    transform(eye,local,&g.model[g.top]);
    transform(out->p,eye,&g.proj);
    for (int i=0;i<2;i++) {
        out->p[i]=out->p[i]*g.viewport[i]+out->p[3]*g.viewport[i+2];
        out->uv[i]=(float)(s16)be16(p+8+i*2)*g.scale[i]/32;
    }
    if (g.geom&0x10000) {
        float z=out->p[3]>0?out->p[2]/out->p[3]:1;
        float amount=z*(s16)(g.factors>>16)+(s16)g.factors;
        out->visibility=fminf(1,fmaxf(0,amount/255));
    } else out->visibility=0;
    out->p[2]=(out->p[2]+out->p[3])*0.5f;
    out->color=be32(p+12);
    if (g.geom&0x20000) {
        float rgb[3];
        for (int j=0;j<3;j++) {
            local[j]=(float)(int8_t)p[12+j];
            rgb[j]=(float)g.light[g.lights][j];
        }
        /* The RSP transforms directions into object space and normalizes
         * them there. Signed light bytes encode direction, not intensity.
         * Keep the magnitude of the vertex's signed fractional normal. */
        for (u32 i=0;i<g.lights;i++) {
            float dot=0,len2=0;
            for (int j=0;j<3;j++) {
                float dir=0;
                for (int k=0;k<3;k++)
                    dir+=g.model[g.top].mat[j][k]*(int8_t)g.light[i][8+k];
                dot+=dir*local[j];
                len2+=dir*dir;
            }
            if (len2>0) dot/=128*sqrtf(len2);
            if (dot>0) for (int j=0;j<3;j++) rgb[j]+=dot*g.light[i][j];
        }
        out->color=p[15];
        for (int j=0;j<3;j++) out->color|=(u32)fminf(255,rgb[j])<<(24-8*j);
        if (g.geom&0x40000) {
            float normal[4];
            local[3]=0;
            transform(normal,local,&g.model[g.top]);
            float len=sqrtf(normal[0]*normal[0]+normal[1]*normal[1]+normal[2]*normal[2]);
            for (int j=0;j<2;j++) out->uv[j]=(1+(len>0?normal[j]/len:0))*512*g.scale[j];
        }
    }
}
static void emit(Vertex v,int rect,u32 tile,u32 source) {
    if (frame.count>=MAX_VERTS) return;
    v.prim=g.prim; v.env=g.env;
    v.cc0=g.cc[0]; v.cc1=g.cc[1];
    v.mode=(g.other[1]>>20&3)<<2;
    if (!rect && (g.geom&1)) v.mode|=g.other[0]>>4&3;
    /* F3DEX screen-space panels can sit just before the orthographic
     * near plane. With geometry depth off, keep them in D3D's clip volume. */
    if (f3dex && !rect && !(g.geom&1) && v.p[3]==1 && g.proj.mat[2][3]==0)
        v.p[2]=0;
    v.fog=g.fog;
    if (!rect && (g.other[0]>>30)==3 && (g.geom&0x10000)) v.mode|=128;
    if ((v.mode&1) && (g.other[0]&0xc00)==0xc00)
        v.p[2]=fmaxf(0,v.p[2]-v.p[3]*0.00001526f);
    if ((g.other[0]&0x4000) && rect!=2) v.mode|=16;
    if ((g.other[0]&3) || (g.other[0]&0x1000)) v.mode|=32;
    if (rect==2) v.mode=64;
    /* Shadow volumes draw black into the Z image with Z compare enabled.
     * Mark the passing samples as near depth without touching visible RGB. */
    if (!rect && g.depth && g.image==g.depth) v.mode|=DEPTH_MASK;
    if (rect==1 || (!rect && g.textured)) texture_bind(&g.t,tile,&v);
    else { v.w=v.h=1; v.base=0; }
    /* One/two-cycle G_TF_BILERP and G_TF_AVERAGE use the RDP's 3-point
     * filter. Perspective triangles sample at texel centers; rectangles
     * already carry corner S/T. COPY sprites and orthographic screen
     * geometry keep their original texels. */
    u32 filter=g.other[1]>>12&3;
    if (v.base && filter>=2 && (v.mode&12)<8 && (rect==1?g.blend:source!=0)) {
        v.mode|=rect==1?RECT_FILTER:256;
        if (filter==3) v.mode|=AVERAGE;
    }
    v.p[0]/=wide;
    v.p[1]/=tall;
    if (frame.count%3==0) frame.clip[frame.count/3]=g.clip;
    frame.source[frame.count]=source;
    frame.v[frame.count++]=v;
}
static void tri(u32 word) {
    u32 k=f3dex?2:10;
    Vertex *a=&g.v[((word>>16&255)/k)&63],*b=&g.v[((word>>8&255)/k)&63],*c=&g.v[((word&255)/k)&63];
    float x=b->p[0]*a->p[3]-a->p[0]*b->p[3],y=b->p[1]*a->p[3]-a->p[1]*b->p[3];
    float z=x*(c->p[1]*a->p[3]-a->p[1]*c->p[3])-y*(c->p[0]*a->p[3]-a->p[0]*c->p[3]);
    if (a->p[3]>0 && ((g.geom&0x2000 && z<=0) || (g.geom&0x1000 && z>=0))) return;
    u32 start=frame.count;
    emit(*a,0,g.tile,g.source[a-g.v]);
    emit(*b,0,g.tile,g.source[b-g.v]);
    emit(*c,0,g.tile,g.source[c-g.v]);
    /* Double-sided translucent cockpit surfaces straddle the eye. The
     * near-plane cut becomes visible beyond the original safe area. Halve
     * their near distance while keeping the far plane and XY projection. */
    if (wide>1 && !(g.geom&0x3000) && (frame.v[start].mode&19)==17 &&
        (a->p[3]<0 || b->p[3]<0 || c->p[3]<0)) {
        for (u32 i=start;i<frame.count;i++) {
            float *p=frame.v[i].p;
            p[2]=(p[2]+p[3])*0.5f;
        }
    }
}
static void modify(u32 index,u32 where,u32 value) {
    if (index>=32) return;
    Vertex *v=g.v+index;
    switch (where) {
    case 0x10: v->color=value; break;
    case 0x14:
        v->uv[0]=(float)(s16)(value>>16)/32;
        v->uv[1]=(float)(s16)value/32;
        break;
    case 0x18:
        g.source[index]=0;
        v->p[0]=((float)(s16)(value>>16)*g.pixel/640-1)*v->p[3];
        v->p[1]=(1-(float)(s16)value*g.pixel/480)*v->p[3];
        break;
    case 0x1c: v->p[2]=(float)value/65536/1023*v->p[3]; break;
    }
}
static int outside(u32 first,u32 last) {
    if (last>=32 || first>last) return 0;
    u32 mask=63;
    for (u32 j=first;j<=last;j++) {
        float *p=g.v[j].p;
        mask&=(p[0]<-p[3]*wide?1u:0)|(p[0]>p[3]*wide?2u:0)|
              (p[1]<-p[3]*tall?4u:0)|(p[1]>p[3]*tall?8u:0)|
              (p[2]<0?16u:0)|(p[2]>p[3]?32u:0);
    }
    return mask!=0;
}
static void rectangle(u32 a,u32 b,u32 st,u32 delta) {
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
    if (!fill && !g.textured && cycle==1 && (g.cc[1]&0x1ff)==0x38 &&
        ((r-x>=319 && d-y<=20) || (d-y>=210 && r-x<=12))) {
        if (y==1) y=0;
        if (r==319) r=320;
    }
    int cover=x*g.pixel<=8 && y*g.pixel<=8 && r*g.pixel>=312 && d*g.pixel>=232;
    static const int corners[]={0,1,2,1,3,2};
    for (int i=0;i<6;i++) {
        int j=corners[i];
        float px=j&1?r:x,py=j&2?d:y;
        v.p[0]=px*g.pixel/160-1;
        v.p[1]=1-py*g.pixel/120;
        if (wide>1 && cover) {
            v.p[0]=j&1?wide:-wide;
            v.p[1]=j&2?-1.0f:1.0f;
            if (!fill) { px=(160+160*v.p[0])/g.pixel; py=(120-120*v.p[1])/g.pixel; }
        } else if (x==0 && r*g.pixel>=319 && (fill || !g.textured)) v.p[0]*=wide;
        else if (y*g.pixel<=8 && d*g.pixel>=220 && (r-x)*g.pixel<=12) {
            if (x==0) v.p[0]-=wide-1;
            if (r*g.pixel>=319) v.p[0]+=wide-1;
        }
        int flip=(a>>24)==0xe5;
        v.uv[0]=s+(flip?py-y0:px-x0)*ds-su;
        v.uv[1]=t+(flip?px-x0:py-y0)*dt-sv;
        emit(v,fill?(cycle==3?2:3):1,b>>24&7,0);
    }
}
/* F3DEX2 moved the geometry commands and repacked their fields. Map
 * shared commands to the original decoder, retaining the RDP words. */
static u32 geometry(u32 bits) {
    return (bits&~0x3600u)|((bits&0x600)<<3);
}
static u32 decode2(u32 a,u32 b,u32 *id) {
    switch (a>>24) {
    case 1: return 0x101;
    case 2: return 0xb2;
    case 3: return 0xbe;
    case 4: return 0xb0;
    case 5: tri(a); break;
    case 6: case 7: return 0xb1;
    case 0xd7: return 0xbb;
    case 0xd8: g.top=(b>>6)<g.top?g.top-(b>>6):0; break;
    case 0xd9: g.geom=(g.geom&geometry(a&0xffffff))|geometry(b); break;
    case 0xda:
        *id=((a&4)>>2)|(a&2)|((~a&1)<<2);
        return 1;
    case 0xdb:
        if (*id==2) g.lights=(b/24)&7;
        if (*id==6) g.seg[a>>2&15]=b;
        if (*id==8) g.factors=b;
        if (*id==10) {
            u32 offset=a&65535,light=offset/24;
            if (light<9 && offset%24==0) put32(g.light[light],b);
        }
        break;
    case 0xdc:
        if ((a&255)==8) *id=128;
        else if ((a&255)==10 && (a&0xff00)>=0x600) *id=134+2*((a>>8&255)/3-2);
        else break;
        return 3;
    case 0xde: return 6;
    case 0xdf: return 0xb8;
    case 0xe1: return 0xb4;
    case 0xe2: case 0xe3: {
        u32 len=(a&31)+1,shift=32-len-(a>>8&31);
        if (shift>=32) break;
        u32 mask=(UINT32_MAX>>(32-len))<<shift;
        u32 *mode=&g.other[a>>24&1];
        *mode=(*mode&~mask)|(b&mask);
        g.t.tlut=g.other[1]>>14&3;
        break;
    }
    default: if ((a>>24)>=0xe4) return a>>24;
    }
    return 0;
}
static int composing;
void gbi(u32 data,u32 size) {
    u32 pc=data,stack[32],sp=0;
    if (!span(data,size)) return;
#if !CART_MONITOR
    if (quiet_step || !render) return;
#endif
    gbi_wide();
    /* A single VI can submit separate clear, scene and sync lists. Keep
     * the RDP target and geometry until the last task has completed. */
    if (!composing) {
        memset(&g,0,sizeof(g));
        g.clip=(Scissor){0,0,1,1};
        g.t.changed=1;
        g.pixel=1;
        g.viewport[0]=g.viewport[1]=1;
        g.prim=g.env=0xffffffff;
        frame.count=0; frame.used=1; frame.tex[0]=0xffffffff;
    }
    for (u32 steps=0;steps<100000 && frame.count<=MAX_VERTS-6;steps++) {
        u8 *p=span(pc,8);
        if (!p) break;
        u32 a=be32(p),b=be32(p+4),op=a>>24,id=a>>16&255,addr=physical(b);
        pc+=8;
        if (f3dex==2) op=decode2(a,b,&id);
        switch (op) {
        case 1: matrix(id,addr); break;
        case 3:
            p=span(addr,16);
            if (!p) break;
            if (id==128) {
                g.viewport[0]=(float)(s16)be16(p)*g.pixel/640;
                g.viewport[1]=(float)(s16)be16(p+2)*g.pixel/480;
                g.viewport[2]=(float)(s16)be16(p+8)*g.pixel/640-1;
                g.viewport[3]=1-(float)(s16)be16(p+10)*g.pixel/480;
            } else if (id>=134 && id<=150) memcpy(g.light[(id-134)/2],p,16);
            break;
        case 0x101: case 4: {
            u32 n=f3dex?a>>10&63:(id>>4)+1,start=f3dex?id>>1:id&15;
            if (op==0x101) {
                n=a>>12&255;
                u32 limit=a>>1&127;
                if (limit<n || limit>32) break;
                start=limit-n;
            }
            p=span(addr,n*16);
            if (p && start+n<=64) for (u32 i=0;i<n;i++) {
                vertex(&g.v[start+i],p+16*i);
                /* Rectangles and orthographic geometry are discrete, even
                 * when drawn in one/two-cycle mode with a depth buffer. */
                g.source[start+i]=g.proj.mat[2][3]!=0 ? addr+16*i+1 : 0;
            }
            break;
        }
        case 6:
            if (!id) { if (sp==32) goto end; stack[sp++]=pc; }
            pc=addr;
            break;
        case 0xb0: {
            Vertex *v=g.v+((a&4095)/2&31);
            if (f3dex && v->p[2]*1023<=(float)(s32)b*v->p[3]) pc=physical(g.half);
            break;
        }
        case 0xb1: tri(a); tri(b); break;
        case 0xb2: if (f3dex) modify((a&65535)/2,id,b); break;
        case 0xb4: g.half=b; break;
        case 0xbe:
            if (f3dex && outside((a&65535)/2,(b&65535)/2)) {
                if (!sp) goto end;
                pc=stack[--sp];
            }
            break;
        case 0xb6: g.geom&=~b; break;
        case 0xb7: g.geom|=b; break;
        case 0xb8:
            if (!sp) goto end;
            pc=stack[--sp];
            break;
        case 0xb9: case 0xba: {
            u32 shift=a>>8&31,len=a&255,mask=len>=32?UINT32_MAX:((1u<<len)-1)<<shift;
            u32 *mode=&g.other[op-0xb9];
            *mode=(*mode&~mask)|(b&mask);
            g.t.tlut=g.other[1]>>14&3;
            break;
        }
        case 0xbb:
            g.textured=f3dex==2?a&2:a&255; g.tile=a>>8&7;
            g.scale[0]=(float)(b>>16)/65536; g.scale[1]=(float)(b&65535)/65536;
            break;
        case 0xbc:
            if ((a&255)==8) g.factors=b;
            if ((a&255)==6) g.seg[a>>10&15]=b;
            if ((a&255)==2) g.lights=((b&0xffff)/32-1)&7;
            break;
        case 0xbd: if (g.top) g.top--; break;
        case 0xbf: tri(b); break;
        case 0xe4: case 0xe5:
            p=span(pc,16);
            if (p) rectangle(a,b,be32(p+4),be32(p+12));
            pc+=16;
            break;
        case 0xed:
            g.clip=gbi_scissor((float)(a>>12&4095)*g.pixel/4,(float)(a&4095)*g.pixel/4,
                               (float)(b>>12&4095)*g.pixel/4,(float)(b&4095)*g.pixel/4);
            break;
        case 0xf6: rectangle(a,b,0,0); break;
        case 0xf7: g.fill=b; break;
        case 0xf8: g.fog=b; break;
        case 0xfa: g.prim=b; break;
        case 0xfb: g.env=b; break;
        case 0xfc: g.cc[0]=a; g.cc[1]=b; break;
        case 0xfe: g.depth=addr; break;
        case 0xff:
            g.image=addr;
            /* Stadium switches to a 640x480 target for menus. Keep
             * texture coordinates in guest pixels at both resolutions. */
            g.pixel=f3dex==2 && (a&4095)==639?0.5f:1.0f;
            break;
        case 0xf0: case 0xf2: case 0xf3: case 0xf4: case 0xf5: case 0xfd:
            texture_cmd(&g.t,a,b,addr);
            break;
        }
    }
end:
#if CART_MONITOR
    if (g.image && g.image!=g.depth) monitor_write(g.image);
#endif
    if (quiet_step || !render) return;
    composing=1;
    if (f3dex!=2) gbi_end_vi();
}
void gbi_end_vi(void) {
    if (!composing) return;
    composing=0;
    gbi_gradient();
    gbi_backdrop();
    gbi_sky();
    gbi_hud();
    gbi_present();
}
