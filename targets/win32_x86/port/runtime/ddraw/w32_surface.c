#include "w32_packs.h"
#define INVALID 0x80070057u

typedef struct { u32 x,y,w,h; } Rect;
static int rect(WObject *o,u32 p,Rect *r)
{
    r->x=p ? rd32(p) : 0; r->y=p ? rd32(p+4) : 0;
    r->w=(p ? rd32(p+8) : o->ddraw.width)-r->x;
    r->h=(p ? rd32(p+12) : o->ddraw.height)-r->y;
    return r->w && r->h && r->x<o->ddraw.width && r->y<o->ddraw.height && r->w<=o->ddraw.width-r->x && r->h<=o->ddraw.height-r->y;
}

static void pixel(u32 p)
{
    memset(w_ptr(p,32,1),0,32);
    wr32(p,32); wr32(p+4,0x60); wr32(p+12,8);
}

static int copy_pixel(const WObject *src,const WObject *dst,u32 flags,u8 from,u8 to)
{
    const u32 *sk=src->ddraw.key[1],*dk=dst->ddraw.key[0];
    if ((flags&1) && (src->ddraw.key_mask&2) && from>=sk[0] && from<=sk[1]) return 0;
    if ((flags&2) && (dst->ddraw.key_mask&1) && (to<dk[0] || to>dk[1])) return 0;
    return 1;
}

static u32 blt(WObject *dst,const u32 *a)
{
    Rect d,s;
    if (dst->locked || !rect(dst,a[1],&d)) return INVALID;
    u8 *to=w_ptr(dst->data,dst->bytes,1)+d.y*dst->ddraw.pitch+d.x;
    if (a[4]&0x400) {
        if (!a[5]) return INVALID;
        for (u32 y=0;y<d.h;++y) memset(to+y*dst->ddraw.pitch,(int)rd8(a[5]+80),d.w);
    } else {
        if (!a[2]) return INVALID;
        WObject *src=w_object(a[2],W_SURFACE);
        if (src->ddraw.lost) return 0x887601c2u;
        if (src->ddraw.dc || src->locked || !rect(src,a[3],&s)) return INVALID;
        u8 *from=w_ptr(src->data,src->bytes,0),*copy=NULL;
        if (src==dst) {
            copy=malloc(src->bytes);
            if (!copy) return 0x8007000eu;
            memcpy(copy,from,src->bytes); from=copy;
        }
        for (u32 y=0;y<d.h;++y) {
            u8 *row=from+(s.y+y*s.h/d.h)*src->ddraw.pitch+s.x;
            u8 *out=to+y*dst->ddraw.pitch;
            u32 flags=((a[4]&0x8000) ? 1u : 0u)|((a[4]&0x2000) ? 2u : 0u);
            if (s.w==d.w && !flags) memcpy(out,row,d.w);
            else for (u32 x=0;x<d.w;++x) {
                u8 v=row[x*s.w/d.w];
                if (copy_pixel(src,dst,flags,v,out[x])) out[x]=v;
            }
        }
        free(copy);
    }
    w_draw(dst); return 0;
}

static u32 fast(WObject *dst,const u32 *a)
{
    Rect r;
    if (!a[3] || dst->locked || (a[5]&~0x33u)) return INVALID;
    WObject *src=w_object(a[3],W_SURFACE);
    if (src->ddraw.lost) return 0x887601c2u;
    if (src->ddraw.dc || src->locked || !rect(src,a[4],&r) || a[1]>=dst->ddraw.width || a[2]>=dst->ddraw.height ||
        r.w>dst->ddraw.width-a[1] || r.h>dst->ddraw.height-a[2]) return INVALID;
    for (u32 y=0;y<r.h;++y) {
        u32 j=src==dst && a[2]>r.y ? r.h-y-1 : y;
        u32 from=src->data+(r.y+j)*src->ddraw.pitch+r.x;
        u32 to=dst->data+(a[2]+j)*dst->ddraw.pitch+a[1];
        u8 *out=w_ptr(to,r.w,1),*in=w_ptr(from,r.w,0);
        if (!(a[5]&3)) memmove(out,in,r.w);
        else for (u32 x=0;x<r.w;++x) {
            u32 k=src==dst && to>from ? r.w-x-1 : x;
            if (copy_pixel(src,dst,a[5],in[k],out[k])) out[k]=in[k];
        }
    }
    if (!(dst->flags&16)) w_draw(dst);
    return 0;
}

u32 w_surface(WObject *o,u32 slot,const u32 *a)
{
    if (slot==5 || slot==7 || slot==11 || slot==17 || slot==25) {
        if (o->ddraw.lost) return 0x887601c2u;
        if (o->ddraw.dc) return 0x887601aeu;
    }
    switch (slot) {
    case 5: return blt(o,a);
    case 7: return fast(o,a);
    case 11: {
        if (!o->ddraw.back || (a[1] && a[1]!=o->ddraw.back)) return INVALID;
        WObject *b=w_object(o->ddraw.back,W_SURFACE);
        if (b->ddraw.lost) return 0x887601c2u;
        if (b->locked || o->locked) return 0x887601aeu;
        u32 temp=o->data; o->data=b->data; b->data=temp;
        w_flip_draw(o); return 0;
    }
    case 12: {
        if (!a[1] || !a[2] || !o->ddraw.back) return INVALID;
        WObject *b=w_object(o->ddraw.back,W_SURFACE);
        u32 caps=rd32(a[1]);
        if (!caps || (caps&b->flags)!=caps) return 0x887600ffu;
        ++b->refs; wr32(a[2],b->va); return 0;
    }
    case 13: case 18: return o->locked || o->ddraw.dc ? 0x887601aeu : 0;
    case 16: case 29: {
        u32 key=a[1]&8 ? 1 : 0;
        if (!(a[1]&10)) return INVALID;
        if (slot==16) {
            if (!(o->ddraw.key_mask&(1u<<key))) return 0x887600d7u;
            memcpy(w_ptr(a[2],8,1),o->ddraw.key[key],8);
        } else if (!a[2]) o->ddraw.key_mask&=~(1u<<key);
        else {
            o->ddraw.key_mask|=1u<<key;
            memcpy(o->ddraw.key[key],w_ptr(a[2],8,0),8);
        }
        return 0;
    }
    case 17: case 26:
        if (!w_has_gdi) return 0x80004001u;
        if (slot==17) {
            if (!a[1] || o->locked || !w_surface_dc(o,1)) return INVALID;
            wr32(a[1],o->ddraw.dc);
        } else {
            if (!a[1] || o->ddraw.dc!=a[1]) return INVALID;
            w_surface_dc(o,0); w_draw(o);
        }
        return 0;
    case 20:
        if (!o->ddraw.palette || !a[1]) return 0x8876017cu;
        ++w_object(o->ddraw.palette,W_PALETTE)->refs;
        wr32(a[1],o->ddraw.palette); return 0;
    case 22: {
        u32 d=a[1];
        if (!d || rd32(d)!=108) return INVALID;
        memset(w_ptr(d+4,104,1),0,104); wr32(d+4,0x100f);
        wr32(d+8,o->ddraw.height); wr32(d+12,o->ddraw.width); wr32(d+16,o->ddraw.pitch);
        pixel(d+72); wr32(d+104,o->flags); return 0;
    }
    case 24: return o->ddraw.lost ? 0x887601c2u : 0;
    case 14:
        if (!a[1]) return INVALID;
        wr32(a[1],o->flags); return 0;
    case 21: if (!a[1]) return INVALID; pixel(a[1]); return 0;
    case 25: {
        Rect r;
        u32 d=a[2];
        if (!d || rd32(d)!=108 || o->locked || !rect(o,a[1],&r)) return INVALID;
        o->locked=o->data+r.y*o->ddraw.pitch+r.x;
        memset(w_ptr(d+4,104,1),0,104);
        wr32(d+4,0x180f); wr32(d+8,r.h); wr32(d+12,r.w); wr32(d+16,o->ddraw.pitch);
        wr32(d+36,o->locked); pixel(d+72); wr32(d+104,o->flags);
        return 0;
    }
    case 27:
        if (!w_focused && o->ddraw.lost) return 0x887601c2u;
        o->ddraw.lost=0;
        if (o->ddraw.back) w_object(o->ddraw.back,W_SURFACE)->ddraw.lost=0;
        return 0;
    case 31:
        if (a[1]) ++w_object(a[1],W_PALETTE)->refs;
        if (o->ddraw.palette) w_release(w_object(o->ddraw.palette,W_PALETTE));
        o->ddraw.palette=a[1]; if (!o->ddraw.back) w_draw(o); return 0;
    case 32:
        if (!o->locked || (a[1] && a[1]!=o->locked)) return INVALID;
        o->locked=0; w_draw(o); return 0;
    default: w_fail("surface slot",slot);
    }
}
