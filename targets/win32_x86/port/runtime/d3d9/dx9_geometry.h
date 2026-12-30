/* DrawPrimitive[UP] and DrawIndexedPrimitive[UP]. The guest can rewrite
 * any unlocked buffer between submissions. Upload only the referenced
 * interval, keeping the original index words and instance divisors. */
#include <emmintrin.h>
typedef struct { void *data; u32 capacity; } Scratch9;
static Scratch9 scratch[4];

void n_draw_close(void)
{
    for (u32 i=0;i<4;++i) {
        free(scratch[i].data);
        scratch[i]=(Scratch9){0};
    }
}

static void *reserve(u32 slot,u32 bytes)
{
    Scratch9 *s=scratch+slot;
    if (bytes>s->capacity) {
        u32 n=bytes<4096 ? 4096 : bytes+bytes/2;
        void *p=realloc(s->data,n);
        if (!p) return NULL;
        s->data=p; s->capacity=n;
    }
    return s->data;
}

static u32 index_at(const u8 *src,u32 step,u32 j)
{
    if (!src) return j;
    u32 value=0;
    memcpy(&value,src+j*step,step);
    return value;
}

/* The lowest and highest of n>0 indices. */
static void bounds(const u8 *src,u32 step,u32 n,u32 *low,u32 *high)
{
    u32 a=UINT32_MAX,b=0,j=0;
    if (step==2 && n>=8) {
        /* SSE2 orders signed words only, so flip the sign on the way. */
        __m128i sign=_mm_set1_epi16(-32768),lo=_mm_set1_epi16(32767),hi=sign;
        for (;j+8<=n;j+=8) {
            __m128i v=_mm_xor_si128(_mm_loadu_si128((const __m128i *)(src+2*j)),sign);
            lo=_mm_min_epi16(lo,v); hi=_mm_max_epi16(hi,v);
        }
        u16 l[8],h[8];
        _mm_storeu_si128((__m128i *)l,_mm_xor_si128(lo,sign));
        _mm_storeu_si128((__m128i *)h,_mm_xor_si128(hi,sign));
        for (u32 i=0;i<8;++i) {
            if (a>l[i]) a=l[i];
            if (b<h[i]) b=h[i];
        }
    }
    for (;j<n;++j) {
        u32 k=index_at(src,step,j);
        if (a>k) a=k;
        if (b<k) b=k;
    }
    *low=a; *high=b;
}

/* Fixed-function colours are read as RGBA and swizzled by vs_main.
 * Programmable registers receive the guest's already-swizzled RGBA.
 * Its integer elements are fetched as raw bits and converted by the vertex
 * shader. The fixed path, and packed 10-bit triples, use decode. */
static int formats(const Layout *l,FFLayout *key,int program)
{
    static const u32 formats9[]={DXGI_FORMAT_R32_FLOAT,DXGI_FORMAT_R32G32_FLOAT,
        DXGI_FORMAT_R32G32B32_FLOAT,DXGI_FORMAT_R32G32B32A32_FLOAT,
        DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R8G8B8A8_UINT,DXGI_FORMAT_R16G16_SINT,
        DXGI_FORMAT_R16G16B16A16_SINT,DXGI_FORMAT_R8G8B8A8_UNORM,
        DXGI_FORMAT_R16G16_SNORM,DXGI_FORMAT_R16G16B16A16_SNORM,
        DXGI_FORMAT_R16G16_UNORM,DXGI_FORMAT_R16G16B16A16_UNORM,0,0,
        DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R16G16B16A16_FLOAT};
    if (l->extended) return 0;
    u32 integers=0;
    for (u32 i=0;i<16;++i) {
        key->input[i].format=DXGI_FORMAT_R32G32B32A32_FLOAT;
        key->input[i].slot=16;
        if (!program) key->input[i].offset=i==2 ? 16 : i==3 ? 32 : 0;
    }
    for (u32 i=0;i<l->count;++i) {
        const Element *e=l->e+i;
        u32 k=e->stream,reg=e->reg,fmt=formats9[e->type];
        if (!program) {
            if (e->type>=5 && e->type<=7) return 0;
            if ((!e->usage || e->usage==9) && !e->index) reg=0;
            else if (e->usage==3) reg=1;
            else if (e->usage==10 && e->index<2 && e->type==4) reg=2+e->index;
            else if (e->usage==5 && e->index<2) reg=4+e->index;
            else if (e->usage==10) return 0;
            else continue;
        } else if (e->type==4) {
            UINT support=0;
            fmt=DXGI_FORMAT_B8G8R8A8_UNORM;
            if (FAILED(ID3D11Device_CheckFormatSupport(g_gfx.dev,(DXGI_FORMAT)fmt,&support)) ||
                !(support&D3D11_FORMAT_SUPPORT_IA_VERTEX_BUFFER)) return 0;
        }
        if (reg>=16) continue;
        if (e->type>=5 && e->type<=7) integers|=1u<<reg;
        if (!fmt || ((e->offset|l->src[k].stride)&3) || l->src[k].stride>2048) return 0;
        key->input[reg].slot=k;
        key->input[reg].offset=e->offset;
        key->input[reg].format=fmt;
        key->stride[k]=l->src[k].stride;
        key->divisor[k]=l->src[k].divisor;
    }
    nine.regs[0].b[0][3]=integers;
    return 1;
}

static int geometry(const Layout *l,FFGeometry *g,u32 first,u32 last,u32 instances)
{
    for (u32 k=0;k<16;++k) if (l->src[k].data) {
        u32 div=l->src[k].divisor,stride=l->src[k].stride;
        u64 off=div ? 0 : (u64)first*stride;
        /* The final record need only contain its declared fields. The
         * next record's alignment padding may lie outside the buffer. */
        u64 end=(u64)(div ? (instances-1)/div : last)*stride+l->src[k].extent;
        if (end>l->src[k].bytes) return 0;
        g->bytes[k]=(u32)(end-off);
        g->data[k]=l->src[k].data+off;
    }
    return 1;
}

/* Conversion-only fallback for unusual declarations, sparse spans, and
 * user memory. Retain indexing even here. A small direct-mapped cache
 * avoids allocating a table the size of the guest vertex address space. */
static int converted(const Layout *l,FFDraw *d,u32 va,const u8 *src,u32 step,
                     s64 base,u32 instances,int fan)
{
    u32 count=d->count;
    FFVertex *vertices=reserve(0,count*sizeof *vertices);
    Inputs *inputs=d->vs ? reserve(1,count*sizeof *inputs) : NULL;
    u32 *indices=src || fan ? reserve(2,count*4) : NULL;
    if (!vertices || (d->vs && !inputs) || ((src || fan) && !indices)) return 0;
    u32 cache[256]={0},keys[256]={0},used=0,batch=count/instances;
    for (u32 i=0;i<count;++i) {
        u32 j=i%batch;
        if (!j && i) memset(cache,0,sizeof cache);
        if (fan) j=j%3 ? j/3+j%3 : 0;
        u32 index=(u32)(base+index_at(src,step,j)),slot=index&255;
        if (!indices || !cache[slot] || keys[slot]!=index) {
            memset(vertices+used,0,sizeof *vertices);
            if (inputs) memset(inputs+used,0,sizeof *inputs);
            if (!decode(l,va,index,i/batch,vertices+used,inputs ? inputs+used : NULL)) return 0;
            keys[slot]=index; cache[slot]=++used;
        }
        if (indices) indices[i]=cache[slot]-1;
    }
    if (indices) {
        d->indices=count; d->index_bytes=4; d->index=(const u16 *)indices;
    }
    d->count=used;
    d->vertices=vertices; d->inputs=inputs;
    return 1;
}

static int prepare_draw(FFDraw *d,FFGeometry *g,const Layout *l,const u32 *a,u32 slot,
                        u32 n,u32 va,u32 ip,u32 step,u32 instances)
{
    int up=slot>=83,fan=a[1]==6;
    const u8 *src=step ? w_span(ip,n*step,0) : NULL;
    if (step && !src) return 0;
    s64 base=slot==81 ? (s64)a[2] : slot==82 ? (s32)a[2] : 0;
    u32 low=0,high=n-1;
    if (src) {
        bounds(src,step,n,&low,&high);
        if (low<a[up ? 2 : 3] || high-a[up ? 2 : 3]>=a[up ? 3 : 4]) return 0;
    }
    if (base+low<0 || base+high>UINT32_MAX) return 0;
    nine.regs[0].b[0][3]=0;
    if (up || low>INT32_MAX || high-low>1048576 || !formats(l,&g->key,d->vs!=NULL) ||
        ((d->prim==3 || d->prim==5) && high==(step==2 ? 65535u : UINT32_MAX)))
        return converted(l,d,va,src,step,base,instances,fan);
    if (!geometry(l,g,(u32)(base+low),(u32)(base+high),instances)) return 0;
    d->geometry=g; d->instances=instances;
    d->count/=instances;
    if (fan) {
        /* D3D11 has no triangle fan. Generate only its index list. */
        u32 *list=reserve(3,4*d->count);
        if (!list) return 0;
        for (u32 j=0;j<d->count;j++) list[j]=index_at(src,step,j%3 ? j/3+j%3 : 0);
        src=(const u8 *)list; step=4;
    }
    if (src) {
        d->index=(const u16 *)src;
        d->index_bytes=step; d->indices=d->count;
        d->base_vertex=-(int)low;
    }
    return 1;
}
