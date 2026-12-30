/* CPU subresources are canonical. Guest rects and boxes use exclusive ends. */
#include "d3d9/dx9.h"
#include "dxmath.h"

typedef struct { u32 l,t,r,b,front,back; } Box;
typedef struct { Image9 desc; u32 data,pitch,slice; Box box; } Plane;
void x_compress(Image9 m,u32 data,const u32 *argb);

static int plane(Plane *p,WObject *o,u32 level,u32 face,u32 rect,int volume)
{
    u32 f=o->d3d9.format;
    if (o->locked || (f>26 && f!=50 && f!=51 && !n_bc(f)) || !n_sync(o,0)) return 0;
    p->data=n_sub(o,level,face,&p->desc);
    if (!p->data) return 0;
    Image9 s=p->desc;
    p->pitch=s.pitch; p->slice=s.pitch*s.h;
    Box b={0,0,s.w,s.h,0,s.d};
    if (rect) memcpy(&b,w_ptr(rect,volume ? 24 : 16,0),volume ? 24 : 16);
    p->box=b;
    return b.l<b.r && b.r<=s.w && b.t<b.b && b.b<=s.h && b.front<b.back && b.back<=s.d;
}

/* Compressed surfaces are filtered as ARGB. DXT2 and DXT4 would also need
 * their colours premultiplied, so they are not written. */
static int linear(FFImage *image,Plane *p,int write)
{
    u32 bc=n_bc(p->desc.format);
    if (!bc) { *image=n_pixels(p->desc,p->data,write); return 1; }
    if (write && (bc==2 || bc==4)) return 0;
    *image=(FFImage){.width=p->desc.w,.height=p->desc.h,.bits=32,.mask={0xff0000,0xff00,255,0xff000000}};
    p->pitch=p->desc.w*4; p->slice=p->pitch*p->desc.h;
    return n_expand(image,p->desc,p->data,bc);
}

/* Equal formats and sizes need no conversion, and compressing a block again
 * would lose quality. */
static int same(Plane *to,Plane *from,u32 key)
{
    Box d=to->box,s=from->box;
    u32 f=to->desc.format,bc=n_bc(f),unit=bc ? 4 : 1,w=d.r-d.l,h=d.b-d.t;
    if (key || f!=from->desc.format || w!=s.r-s.l || h!=s.b-s.t || d.back-d.front!=s.back-s.front) return 0;
    if (bc && ((d.l|d.t|s.l|s.t)%4 || (d.r%4 && d.r!=to->desc.w) || (d.b%4 && d.b!=to->desc.h))) return 0;
    u32 n=n_pitch(f,w),step=n_pitch(f,1);
    u32 out=bc ? to->pitch*((to->desc.h+3)/4) : to->slice,in=bc ? from->pitch*((from->desc.h+3)/4) : from->slice;
    for (u32 z=0;z<d.back-d.front;++z) for (u32 y=0;y<(h+unit-1)/unit;++y)
        memmove(w_ptr(to->data+(d.front+z)*out+(d.t/unit+y)*to->pitch+d.l/unit*step,n,1),
                w_ptr(from->data+(s.front+z)*in+(s.t/unit+y)*from->pitch+s.l/unit*step,n,0),n);
    return 1;
}

static u32 blit(Plane *to,Plane *from,u32 filter,u32 key)
{
    FFImage dst,src;
    if (same(to,from,key)) return 0;
    if (!linear(&dst,to,1)) return UNSUP;
    if (!linear(&src,from,0)) {
        if (n_bc(to->desc.format)) free((void *)dst.pixels);
        return OOM;
    }
    Box d=to->box,s=from->box;
    for (u32 z=d.front;z<d.back;++z) for (u32 y=d.t;y<d.b;++y) for (u32 x=d.l;x<d.r;++x) {
        u32 i=s.l+(x-d.l)*(s.r-s.l)/(d.r-d.l);
        u32 j=s.t+(y-d.t)*(s.b-s.t)/(d.b-d.t);
        u32 k=s.front+(z-d.front)*(s.back-s.front)/(d.back-d.front);
        u32 count=0;
        u64 sum[4]={0};
        int box=(filter&65535)>=3;
        u32 nx=box ? (s.r-s.l)/(d.r-d.l) : 1,ny=box ? (s.b-s.t)/(d.b-d.t) : 1;
        u32 nz=box ? (s.back-s.front)/(d.back-d.front) : 1;
        for (u32 w=0;w<(nz ? nz : 1);++w) for (u32 v=0;v<(ny ? ny : 1);++v)
            for (u32 u=0;u<(nx ? nx : 1);++u) {
                u32 offset=(k+w)*from->slice+(j+v)*from->pitch+(i+u)*(src.bits/8);
                u32 color=ff_unpack(&src,src.pixels+offset);
                if (key && color==key) color=0;
                for (u32 ch=0;ch<4;++ch) sum[ch]+=(color>>(8*ch))&255;
                ++count;
            }
        u32 result=0;
        for (u32 ch=0;ch<4;++ch) result|=(u32)((sum[ch]+count/2)/count)<<(ch*8);
        n_pack(&dst,(u8 *)dst.pixels+z*to->slice+y*to->pitch+x*(dst.bits/8),result);
    }
    if (n_bc(from->desc.format)) free((void *)src.pixels);
    if (n_bc(to->desc.format)) {
        x_compress(to->desc,to->data,(const u32 *)dst.pixels);
        free((void *)dst.pixels);
    }
    return 0;
}

/* Copy complete compressed rows without converting or inferring a pixel
 * stride from a BC pitch. Source rows and volume slices can have padding. */
static u32 load_blocks(WObject *o,const u32 *a,int volume)
{
    Image9 m=o->d3d9;
    u32 idx=volume ? 8 : 7;
    if (a[4]!=m.format || a[2] || !a[idx] || a[idx+2] || o->locked ||
        (m.parent && n_obj(m.parent)->locked)) return UNSUP;
    Box box={0,0,0,0,0,1};
    memcpy(&box,w_ptr(a[idx],volume ? 24 : 16,0),volume ? 24 : 16);
    if (box.l || box.t || box.front || box.r!=m.w || box.b!=m.h || box.back!=m.d) return UNSUP;
    u32 rows=(m.h+3)/4;
    u64 span=(u64)a[5]*(rows-1)+m.pitch;
    if (a[5]<m.pitch || (volume && a[6]<span)) return BAD;
    u32 slice=volume ? a[6] : 0;
    span+=(u64)slice*(m.d-1);
    if (span>UINT32_MAX || !w_span(a[3],(u32)span,0)) return BAD;
    for (u32 z=0;z<m.d;++z) for (u32 y=0;y<rows;++y)
        memmove(w_ptr(o->data+(z*rows+y)*m.pitch,m.pitch,1),w_ptr(a[3]+z*slice+y*a[5],m.pitch,0),m.pitch);
    ++(m.parent ? n_obj(m.parent) : o)->d3d9.generation;
    return 0;
}

static u32 load(WApi api,const u32 *a)
{
    int volume=api==A_D3DXLoadVolumeFromMemory || api==A_D3DXLoadVolumeFromVolume;
    int memory=api==A_D3DXLoadVolumeFromMemory || api==A_D3DXLoadSurfaceFromMemory;
    WObject *o=w_object(a[0],volume ? N_VOLUME : N_SURF);
    if (memory && n_bc(o->d3d9.format) && a[4]==o->d3d9.format) return load_blocks(o,a,volume);
    Plane to,from;
    if (!plane(&to,o,0,0,a[2],volume)) return BAD;
    u32 i=memory ? (volume ? 8 : 7) : 5;
    if (memory) {
        if (!a[i] || ((a[4]<21 || a[4]>26) && a[4]!=50 && a[4]!=51)) return UNSUP;
        Box b={0,0,0,0,0,1};
        memcpy(&b,w_ptr(a[i],volume ? 24 : 16,0),volume ? 24 : 16);
        u32 step=n_pitch(a[4],1);
        if (b.l>=b.r || b.t>=b.b || b.front>=b.back || b.r>4096 || b.b>4096 || b.back>256 ||
            a[5]<step*b.r || (u64)a[5]*b.b>0xfffffff) return BAD;
        u32 slice=volume ? a[6] : a[5]*b.b;
        if (slice<a[5]*b.b || (u64)slice*b.back>0xfffffff || !w_span(a[3],slice*b.back,0)) return BAD;
        from=(Plane){{.w=b.r,.h=b.b,.d=b.back,.pitch=step*b.r,.format=a[4]},a[3],a[5],slice,b};
    } else if (!plane(&from,w_object(a[3],volume ? N_VOLUME : N_SURF),0,0,a[i],volume)) return BAD;
    n_discard(o);
    ++(o->d3d9.parent ? n_obj(o->d3d9.parent) : o)->d3d9.generation;
    return blit(&to,&from,a[i+1],a[i+2]);
}

u32 x_filter(WObject *o,u32 first,u32 filter)
{
    if (o->type<N_TEX || o->type>N_CUBE || o->locked) return BAD;
    if (first==UINT32_MAX) first=0;
    if (first>=o->d3d9.levels) return BAD;
    for (u32 face=0;face<(o->type==N_CUBE ? 6u : 1u);++face) {
        for (u32 i=first+1;i<o->d3d9.levels;++i) {
            Plane to,from;
            if (!plane(&to,o,i,face,0,1) || !plane(&from,o,i-1,face,0,1)) return BAD;
            u32 hr=blit(&to,&from,filter,0);
            if (hr) return hr;
        }
    }
    ++o->d3d9.generation; return 0;
}

static u32 fill(WObject *o,const u32 *a)
{
    if (!a[1] || o->locked || (o->d3d9.format>26 && o->d3d9.format!=50 && o->d3d9.format!=51)) return BAD;
    int cube=o->type==N_CUBE;
    u32 p=w_alloc(48),args[]={p,p+16,p+32,a[2]};
    for (u32 face=0;face<(cube ? 6u : 1u);++face) for (u32 i=0;i<o->d3d9.levels;++i) {
        Image9 s;
        u32 data=n_sub(o,i,face,&s);
        FFImage img=n_pixels(s,data,1);
        float dx=1.f/(float)s.w,dy=1.f/(float)s.h;
        float step[]={dx,dy,0};
        memcpy(w_ptr(p+32,12,1),step,12);
        for (u32 y=0;y<s.h;++y) for (u32 x=0;x<s.w;++x) {
            float u=((float)x+.5f)*dx,v=((float)y+.5f)*dy;
            float l=2*u-1,t=2*v-1;
            float uv[][3]={{1,-t,-l},{-1,-t,l},{l,1,t},{l,-1,-t},{l,-t,1},{-l,-t,-1},{u,v,0}};
            memcpy(w_ptr(p+16,12,1),uv[cube ? face : 6],12);
            w_callback(a[1],args,4,0);
            float color[4]; memcpy(color,w_ptr(p,16,0),16);
            u32 value=0;
            static const u32 shifts[]={16,8,0,24};
            for (u32 j=0;j<4;++j) {
                float c=color[j];
                value|=(!(c>0) ? 0u : c>=1 ? 255u : (u32)(c*255+.5f))<<shifts[j];
            }
            n_pack(&img,(u8 *)img.pixels+y*s.pitch+x*(img.bits/8),value);
        }
    }
    ++o->d3d9.generation; return 0;
}

u32 x_codec(WApi api,const u32 *a);

u32 w_x_image(WApi api,const u32 *a)
{
    w_clock_due();
    switch (api) {
    case A_D3DXCreateTexture: return n_create(23,a);
    case A_D3DXCreateCubeTexture: return n_create(25,a);
    case A_D3DXCreateVolumeTexture: return n_create(24,a);
    case A_D3DXFillTexture: return fill(w_object(a[0],N_TEX),a);
    case A_D3DXFillCubeTexture: return fill(w_object(a[0],N_CUBE),a);
    case A_D3DXFilterTexture: return x_filter(n_obj(a[0]),a[2],a[3]);
    case A_D3DXLoadSurfaceFromMemory: case A_D3DXLoadSurfaceFromSurface:
    case A_D3DXLoadVolumeFromMemory: case A_D3DXLoadVolumeFromVolume: return load(api,a);
    default: return x_codec(api,a);
    }
}
