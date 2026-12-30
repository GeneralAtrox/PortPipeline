#include "dx7.h"

static int rectangle(u32 p,const WState_d3d7 *s,u32 r[4])
{
    r[0]=r[1]=0; r[2]=s->width; r[3]=s->height;
    if (p) memcpy(r,w_ptr(p,16,0),16);
    return r[0]<r[2] && r[1]<r[3] && r[2]<=s->width && r[3]<=s->height;
}

int dx_copy_to_target(WObject *o,const u32 src[4],const u32 dst[4])
{
    WObject *target=w_object(dx.target,DX_SURFACE);
    FFDraw d={.fvf=0x144,.prim=5,.count=4,.pc=w_thread->site};
    d.width=target->d3d7.width; d.height=target->d3d7.height;
    FFVertex v[4]={0};
    for (u32 i=0;i<4;++i) {
        u32 x=2*(i&1),y=1+(i&2);
        v[i].p[0]=(float)dst[x]-.5f; v[i].p[1]=(float)dst[y]-.5f;
        v[i].p[3]=1; v[i].diffuse=UINT32_MAX;
        v[i].uv[0]=(float)src[x]/(float)o->d3d7.width;
        v[i].uv[1]=(float)src[y]/(float)o->d3d7.height;
    }
    d.vertices=v;
    FFState s;
    ff_defaults(&s,d.width,d.height);
    s.rs[7]=s.rs[14]=0; s.rs[22]=1;
    s.stage[0][13]=s.stage[0][14]=3;
    FFImage chain[14];
    return ff_begin(w_frames,dx.depth) && dx_bind(&d,0,o,chain) && ff_draw(&s,&d);
}

/* The result lasts until the next capture. */
static u32 *capture(WObject *o,int present)
{
    static u32 *pixels;
    static size_t held;
    u32 w=o->d3d7.width,h=o->d3d7.height;
    size_t size=(size_t)w*h*4;
    if (size>held) {
        free(pixels);
        pixels=malloc(size);
        held=pixels ? size : 0;
        if (!pixels) return NULL;
    }
    if (o->va==dx.target) {
        if (!ff_begin(w_frames,dx.depth) || !ff_read(pixels,w,h,present)) return NULL;
    } else {
        FFImage img=dx_image(o);
        for (u32 y=0;y<h;++y) ff_unpack_row(&img,img.pixels+(s64)y*img.pitch,pixels+y*w,w);
    }
    return pixels;
}

int dx_readback(WObject *o)
{
    u32 *pixels=capture(o,0);
    if (!pixels) return 0;
    FFImage img=dx_image(o);
    u8 *p=dx_pixels(o,1);
    for (u32 y=0;y<img.height;++y) for (u32 x=0;x<img.width;++x)
        ff_pack(&img,p+(s64)y*img.pitch+x*(img.bits/8),pixels[y*img.width+x]|0xff000000u);
    ++o->d3d7.generation;
    return 1;
}

u32 dx_present(WObject *o)
{
    if (o->locked || (o->flags&DX_Z)) return DX_INVALID;
    if (o->d3d7.lost) return DX_LOST;
    /* Keep live Flip and primary Blt on the GPU. History resolves its
     * selected frame on demand. First-frame detection needs nonblank pixels. */
    if (o->va==dx.target) {
        u32 *pixels=NULL;
        if (host_fixed_clock() || w_trace || w_first) {
            pixels=capture(o,1);
            if (!pixels) return DX_FAIL;
        } else if (!ff_begin(w_frames,dx.depth) || !ff_read(NULL,0,0,1)) return DX_FAIL;
        w_present_gpu(o->data,o->d3d7.width,o->d3d7.height,pixels);
        w_async_identity();
    } else {
        u32 *pixels=capture(o,1);
        if (!pixels) return DX_FAIL;
        w_present_dib(o->data,o->d3d7.width,o->d3d7.height,(const u8 *)pixels,NULL);
    }
    return 0;
}

/* A colour fill covers the rectangle with one raw pixel value. */
static u32 fill(WObject *o,const u32 *a)
{
    u32 r[4];
    if (!a[5] || o->d3d7.fourcc || !rectangle(a[1],&o->d3d7,r)) return DX_INVALID;
    FFImage img=dx_image(o);
    u32 n=img.bits/8,color=rd32(a[5]+80);
    int whole=r[2]-r[0]==img.width && r[3]-r[1]==img.height,target=o->va==dx.target;
    if (target && whole) {
        if (!ff_begin(w_frames,dx.depth)) return DX_FAIL;
        ff_clear(1,ff_unpack(&img,(const u8 *)&color),1,0); return 0;
    }
    if (target && !dx_readback(o)) return DX_FAIL;
    u8 *p=dx_pixels(o,1);
    for (u32 y=r[1];y<r[3];++y) for (u32 x=r[0];x<r[2];++x)
        memcpy(p+(s64)y*img.pitch+x*n,&color,n);
    ++o->d3d7.generation;
    if (target) return dx_copy_to_target(o,r,r) ? 0 : DX_FAIL;
    return o->flags&DX_PRIMARY ? dx_present(o) : 0;
}

/* The key compares raw colour bits, without a texture's alpha. */
static int transparent(const WState_d3d7 *s,const u8 *pixel)
{
    u32 v=0;
    memcpy(&v,pixel,s->bits/8);
    for (int i=0;i<3;++i) {
        u32 m=s->mask[i];
        if ((v&m)<(s->key[0]&m) || (v&m)>(s->key[1]&m)) return 0;
    }
    return 1;
}

u32 dx_blit(WObject *dst,const u32 *a)
{
    if (dst->d3d7.lost) return DX_LOST;
    if (dst->locked || (dst->flags&DX_Z)) return DX_INVALID;
    if (!a[2]) return a[4]&0x400 ? fill(dst,a) : DX_INVALID;
    WObject *src=w_object(a[2],DX_SURFACE);
    if (src->d3d7.lost) return DX_LOST;
    if (src->locked || (src->flags&DX_Z)) return DX_INVALID;
    u32 from[4],to[4];
    if (!rectangle(a[3],&src->d3d7,from)) return DX_INVALID;
    /* A clipped window presents the client's complete back buffer. Screen
     * coordinates include its desktop origin, unlike the guest surface. */
    if ((dst->flags&DX_PRIMARY) && src->va==dx.target) return dx_present(src);
    if (!rectangle(a[1],&dst->d3d7,to)) return DX_INVALID;
    if (dst->d3d7.fourcc) { /* compressed data only moves whole */
        if (dst->d3d7.fourcc!=src->d3d7.fourcc || a[1] || a[3] || dst->bytes!=src->bytes) return DX_INVALID;
        memcpy(dx_pixels(dst,1),dx_pixels(src,0),dst->bytes);
        ++dst->d3d7.generation; return 0;
    }
    if (src->va==dx.target && !dx_readback(src)) return DX_FAIL;
    int target=dst->va==dx.target,keyed=(a[4]&0x8000)!=0;
    if (keyed && (!src->d3d7.keyed || src->d3d7.fourcc)) return DX_INVALID;
    if (target && !keyed) return dx_copy_to_target(src,from,to) ? 0 : DX_FAIL;
    if (target && !dx_readback(dst)) return DX_FAIL;
    FFImage in=dx_image(src),out=dx_image(dst);
    u8 *p=dx_pixels(dst,1);
    int raw=!keyed && in.bits==out.bits && !memcmp(in.mask,out.mask,sizeof in.mask) &&
        to[2]-to[0]==from[2]-from[0] && to[3]-to[1]==from[3]-from[1];
    for (u32 y=to[1];y<to[3];++y) {
        if (raw) { /* no conversion, and the rectangles may overlap */
            u32 k=src==dst && to[1]>from[1] ? to[3]-1-(y-to[1]) : y,n=in.bits/8;
            memmove(p+(s64)k*out.pitch+to[0]*n,in.pixels+(s64)(k-to[1]+from[1])*in.pitch+from[0]*n,(to[2]-to[0])*n);
            continue;
        }
        u32 sy=from[1]+(y-to[1])*(from[3]-from[1])/(to[3]-to[1]);
        for (u32 x=to[0];x<to[2];++x) {
            u32 sx=from[0]+(x-to[0])*(from[2]-from[0])/(to[2]-to[0]);
            const u8 *pixel=in.pixels+(s64)sy*in.pitch+sx*(in.bits/8);
            if (keyed && transparent(&src->d3d7,pixel)) continue;
            u32 color=ff_unpack(&in,pixel);
            ff_pack(&out,p+(s64)y*out.pitch+x*(out.bits/8),color);
        }
    }
    ++dst->d3d7.generation;
    if (target) return dx_copy_to_target(dst,to,to) ? 0 : DX_FAIL;
    return dst->flags&DX_PRIMARY ? dx_present(dst) : 0;
}
