#include "dx7.h"
#include <emmintrin.h>

static u32 stride(u32 fvf)
{
    u32 pos=fvf&14,uv=(fvf>>8)&15;
    if ((pos!=2 && pos!=4) || uv>2 || (fvf&~0xfd6u)) return 0;
    return (pos==2 ? 12u : 16u)+(fvf&16 ? 12u : 0u)+(fvf&64 ? 4u : 0u)+(fvf&128 ? 4u : 0u)+8*uv;
}

static __forceinline void decode(u32 fvf,const u8 *p,FFVertex *v)
{
    u32 n=fvf&4 ? 16 : 12;
    memset(v,0,sizeof *v);
    v->p[3]=1; v->diffuse=UINT32_MAX; v->specular=0xff000000u;
    memcpy(v->p,p,n); p+=n;
    if (fvf&16) { memcpy(v->n,p,12); p+=12; }
    if (fvf&64) { memcpy(&v->diffuse,p,4); p+=4; }
    if (fvf&128) { memcpy(&v->specular,p,4); p+=4; }
    memcpy(v->uv,p,8*((fvf>>8)&15));
}

/* The lowest and highest of n indices, eight at a time. */
static void bounds(const u16 *index,u32 n,u32 *low,u32 *high)
{
    if (n<8) {
        u32 a=index[0],b=a;
        for (u32 i=1;i<n;++i) {
            if (index[i]<a) a=index[i];
            if (index[i]>b) b=index[i];
        }
        *low=a; *high=b;
        return;
    }
    const __m128i flip=_mm_set1_epi16(-32768); /* the compares are signed */
    __m128i a=_mm_set1_epi16(32767),b=flip;
    u32 i=0,least=65535,most=0;
    for (;i+8<=n;i+=8) {
        __m128i v=_mm_xor_si128(_mm_loadu_si128((const __m128i *)(index+i)),flip);
        a=_mm_min_epi16(a,v);
        b=_mm_max_epi16(b,v);
    }
    u16 low8[8],high8[8];
    _mm_storeu_si128((__m128i *)low8,_mm_xor_si128(a,flip));
    _mm_storeu_si128((__m128i *)high8,_mm_xor_si128(b,flip));
    for (u32 k=0;k<8;++k) {
        if (low8[k]<least) least=low8[k];
        if (high8[k]>most) most=high8[k];
    }
    for (;i<n;++i) {
        if (index[i]<least) least=index[i];
        if (index[i]>most) most=index[i];
    }
    *low=least; *high=most;
}

u32 dx_create_vb(const u32 *a)
{
    if (!a[1] || !a[2] || rd32(a[1])!=16) return DX_INVALID;
    u32 fvf=rd32(a[1]+8),n=rd32(a[1]+12),size=stride(fvf);
    if (!size || !n || n>0x4000000u/size) return DX_INVALID;
    u32 data=dx_alloc(size*n);
    if (!data) return DX_OOM;
    WObject *o=w_create(DX_VB,a[2]);
    o->flags=rd32(a[1]+4); o->bytes=size*n; o->data=data;
    o->d3d7.fvf=fvf; o->d3d7.stride=size; o->d3d7.count=n;
    return 0;
}

static u32 process(WObject *dst,const u32 *a)
{
    WObject *src=w_object(a[4],DX_VB);
    WState_d3d7 *in=&src->d3d7,*out=&dst->d3d7;
    u32 n=a[3];
    if (!(a[1]&1) || (a[1]&~1u) || a[6]!=dx.device || !(out->fvf&4) || (in->fvf&4) ||
        (out->fvf&16) || src->locked || dst->locked || a[2]>out->count || a[5]>in->count ||
        n>in->count-a[5] || n>out->count-a[2]) return DX_INVALID;
    if (!n) return 0;
    const u8 *input=w_ptr(src->data+a[5]*in->stride,n*in->stride,0);
    u8 *output=w_ptr(dst->data+a[2]*out->stride,n*out->stride,1);
    const FFState *s=&dx.ff;
    for (u32 i=0;i<n;++i) {
        FFVertex v;
        decode(in->fvf,input+i*in->stride,&v);
        for (int m=0;m<3;++m) {
            /* Four independent columns. Preserve the three rounding
             * boundaries and the original left-to-right accumulation. */
            __m128 p=_mm_setzero_ps();
            for (int k=0;k<4;++k)
                p=_mm_add_ps(p,_mm_mul_ps(_mm_set1_ps(v.p[k]),_mm_loadu_ps(s->matrix[m]+4*k)));
            _mm_storeu_ps(v.p,p);
        }
        float rhw=v.p[3]!=0 ? 1/v.p[3] : 0;
        v.p[0]=(float)s->vp[0]+(1+v.p[0]*rhw)*.5f*(float)s->vp[2];
        v.p[1]=(float)s->vp[1]+(1-v.p[1]*rhw)*.5f*(float)s->vp[3];
        v.p[2]=s->min_z+(s->max_z-s->min_z)*v.p[2]*rhw;
        v.p[3]=rhw;
        u8 *p=output+i*out->stride;
        memcpy(p,v.p,16); p+=16;
        if (out->fvf&64) { memcpy(p,&v.diffuse,4); p+=4; }
        if (out->fvf&128) { memcpy(p,&v.specular,4); p+=4; }
        memcpy(p,v.uv,8*((out->fvf>>8)&15));
    }
    return 0;
}

u32 dx_vb(WObject *o,u32 slot,const u32 *a)
{
    switch (slot) {
    case 0: return w_query(o,a,w_guid(a[1],dx_ids[ID_VB]));
    case 3:
        if (!a[2] || o->locked) return DX_INVALID;
        wr32(a[2],o->data);
        if (a[3]) wr32(a[3],o->bytes);
        o->locked=1; return 0;
    case 4:
        if (!o->locked) return DX_INVALID;
        o->locked=0; ++o->d3d7.generation; return 0;
    case 5: return process(o,a);
    case 6:
        wr32(a[1],16); wr32(a[1]+4,o->flags);
        wr32(a[1]+8,o->d3d7.fvf); wr32(a[1]+12,o->d3d7.count); return 0;
    case 7: return 0;
    default: return DX_INVALID;
    }
}

static int submit(FFDraw *d)
{
    WObject *target=w_object(dx.target,DX_SURFACE);
    if (target->locked || target->d3d7.lost || !ff_begin_draw(w_frames,dx.depth)) return 0;
    d->width=target->d3d7.width; d->height=target->d3d7.height;
    FFImage chain[2][14];
    for (u32 k=0;k<2;++k) if (dx.texture[k] &&
        !dx_bind(d,k,w_object(dx.texture[k],DX_SURFACE),chain[k])) return 0;
    if (g_scrub_pick_active) {
        u32 fp=w_thread->cpu.ebp;
        while (d->caller_count<8 && w_span(fp,8,0) && w_code_page(rd32(fp+4))) {
            d->callers[d->caller_count++]=rd32(fp+4);
            if (rd32(fp)<=fp) break;
            fp=rd32(fp);
        }
    }
    d->dirty7=dx_dirty;
    if (!ff_draw(&dx.ff,d)) return 0;
    dx_dirty=0;
    return 1;
}

u32 dx_draw(u32 slot,const u32 *a)
{
    FFDraw d={.prim=a[1],.fvf=a[2],.count=a[4],.pc=w_thread->site};
    u32 p=a[3],size;
    if (!d.prim || d.prim>6 || !d.count || d.count>1048576) return DX_INVALID;
    if (slot>=31) {
        WObject *o=w_object(a[2],DX_VB);
        if (o->locked || a[3]>o->d3d7.count || d.count>o->d3d7.count-a[3]) return DX_INVALID;
        p=o->data+a[3]*o->d3d7.stride;
        d.fvf=o->d3d7.fvf;
        size=o->d3d7.stride;
    } else size=stride(d.fvf);
    if (!size) return DX_INVALID;
    const u8 *bytes=w_span(p,d.count*size,0);
    if (!bytes) return DX_INVALID;
    u32 low=0;
    if (slot==26 || slot==32) {
        d.indices=a[6];
        if (!d.indices || d.indices>4194304) return DX_INVALID;
        d.index=(const u16 *)w_span(a[5],2*d.indices,0);
        if (!d.index) return DX_INVALID;
        u32 high;
        bounds(d.index,d.indices,&low,&high);
        if (high>=d.count) return DX_INVALID;
        /* A draw may name a whole buffer and use a few of its vertices. */
        bytes+=(size_t)low*size;
        d.count=high-low+1;
    }
    d.base_vertex=-(int)low;
    if (d.prim==6) {
        u32 n=d.indices ? d.indices : d.count;
        if (n<3 || (!d.indices && n>65536)) return DX_INVALID;
        d.fan7=n;
        d.indices=3*(n-2);
        d.prim=4;
    }
    d.inputs=bytes;
    d.stride7=size;
    return submit(&d) ? 0 : DX_FAIL;
}
