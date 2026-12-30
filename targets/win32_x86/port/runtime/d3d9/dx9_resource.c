#include "dx9.h"

u32 n_allocate(u32 type,u32 size,u32 out)
{
    if (!w_span(out,4,1) || !size) return BAD;
    u32 alloc[]={64,size},data=w_heap(A_GlobalAlloc,alloc);
    if (!data) return OOM;
    WObject *o=w_create(type,out);
    o->data=data; o->bytes=size; o->d3d9.generation=1;
    return 0;
}

void n_drop(WObject *o)
{
    n_discard(o);
    if (o->d3d9.parent) {
        WObject *parent=n_obj(o->d3d9.parent);
        if (o->locked) parent->locked=0;
        w_release(parent);
    }
    else if (o->data) w_heap(A_GlobalFree,&o->data);
}

static void smaller(Image9 *s)
{
    if (s->w>1) s->w/=2;
    s->pitch=n_pitch(s->format,s->w);
    if (s->h>1) s->h/=2;
    if (s->d>1) s->d/=2;
}

u32 n_sub(WObject *o,u32 level,u32 face,Image9 *s)
{
    *s=o->d3d9;
    if (level>=s->levels || face>=(o->type==N_CUBE ? 6u : 1u)) return 0;
    u32 p=o->data+face*(o->bytes/6);
    while (level--) { p+=n_slice(*s)*s->d; smaller(s); }
    return p;
}

int n_format(u32 type,u32 usage,u32 format)
{
    if ((usage&N_AUTOMIP) && ((type!=N_TEX && type!=N_CUBE) || (format!=21 && format!=22))) return 0;
    if (usage&2) return !(usage&1) && type==N_SURF && (format==75 || format==80);
    if (format==75 || format==80) return 0;
    if (usage&1) return type!=N_VTEX && format!=63 && n_color_format(format)!=DXGI_FORMAT_UNKNOWN;
    return n_pitch(format,1)!=0;
}

u32 n_image(u32 type,u32 w,u32 h,u32 d,u32 levels,u32 usage,u32 format,u32 pool,u32 out)
{
    if (!w || w>4096 || !h || h>4096 || !d || d>256 || pool>3 || levels>14) return BAD;
    if (usage&N_AUTOMIP) {
        if (levels>1 || pool>1) return BAD;
        levels=1; /* Generated sublevels are private to the driver. */
    }
    u32 pitch=n_pitch(format,w);
    if (!n_format(type,usage,format)) return UNSUP;
    Image9 s={w,h,d,pitch,format,pool,usage,0,0,0,1,0,0},m=s;
    u64 bytes=0;
    for (;;) {
        bytes+=(u64)n_slice(m)*m.d;
        ++s.levels;
        if (s.levels==levels || (m.w==1 && m.h==1 && m.d==1)) break;
        smaller(&m);
    }
    if (levels>s.levels) return BAD;
    if (type==N_CUBE) bytes*=6;
    if (bytes>0xfffff00) return OOM;
    u32 hr=n_allocate(type,(u32)bytes,out);
    if (!hr) n_obj(rd32(out))->d3d9=s;
    return hr;
}

FFImage n_pixels(Image9 s,u32 data,int write)
{
    static const u32 masks[][4]={
        {0xff0000,0xff00,255,0xff000000},{0xff0000,0xff00,255,0},
        {0xf800,0x7e0,31,0},{0x7c00,0x3e0,31,0},{0x7c00,0x3e0,31,0x8000},{0xf00,240,15,0xf000}};
    FFImage img={.width=s.w,.height=s.h,.bits=8*s.pitch/s.w,.pitch=(s32)s.pitch,.generation=s.generation};
    img.pixels=w_ptr(data,n_slice(s)*s.d,write);
    if (s.format==50 || s.format==51) {
        img.mask[0]=img.mask[1]=img.mask[2]=255;
        img.mask[3]=s.format==51 ? 0xff00 : 0;
    } else memcpy(img.mask,masks[s.format>=21 && s.format<=26 ? s.format-21 : 0],16);
    return img;
}

static u32 desc(u32 out,Image9 s,int volume)
{
    u32 desc9[]={s.format,volume ? 2u : 1u,s.usage,s.pool,0,0,s.w,s.h};
    if (volume) { desc9[4]=s.w; desc9[5]=s.h; desc9[6]=s.d; }
    u32 bytes=volume ? 28 : 32;
    memcpy(w_ptr(out,bytes,1),desc9,bytes);
    return 0;
}

static u32 lock(WObject *o,Image9 s,u32 p,u32 out,u32 rect,int volume,u32 flags)
{
    if (!p || !w_span(out,volume ? 12 : 8,1) || o->locked || (s.parent && n_obj(s.parent)->locked) || (s.usage&2)) return BAD;
    if ((flags&0x1000) || ((flags&0x2000) && (rect || (flags&16) || !(s.usage&0x200)))) return BAD;
    if (rect) {
        if (!w_span(rect,volume ? 24 : 16,0)) return BAD;
        u32 l=rd32(rect),t=rd32(rect+4),r=rd32(rect+8),b=rd32(rect+12);
        if (l>=r || r>s.w || t>=b || b>s.h) return BAD;
        u32 bc=n_bc(s.format);
        if (bc) {
            if ((l|t)&3 || (r!=s.w && (r&3)) || (b!=s.h && (b&3))) return BAD;
            p+=(t/4)*s.pitch+(l/4)*(bc==1 ? 8 : 16);
        } else p+=t*s.pitch+l*(s.pitch/s.w);
        if (volume) {
            u32 z=rd32(rect+16),end=rd32(rect+20);
            if (z>=end || end>s.d) return BAD;
            p+=z*n_slice(s);
        }
    }
    if (!n_sync(o,0)) return BAD;
    wr32(out,s.pitch);
    if (volume) wr32(out+4,n_slice(s));
    wr32(out+(volume ? 8 : 4),p);
    o->locked=flags&16 ? 3 : 1;
    if (o->d3d9.parent) n_obj(o->d3d9.parent)->locked=2;
    return 0;
}

static u32 unlock(WObject *o)
{
    if (o->locked!=1 && o->locked!=3) return BAD;
    int readonly=o->locked==3;
    o->locked=0;
    WObject *owner=o->d3d9.parent ? n_obj(o->d3d9.parent) : o;
    owner->locked=0;
    if (readonly) return 0;
    ++owner->d3d9.generation;
    n_tags_drop(o);
    return 0;
}

u32 n_resource(WObject *o,u32 slot,const u32 *a)
{
    Image9 *s=&o->d3d9;
    if (!slot) return n_query(o,a);
    if (slot==3) return n_get(nine.device,a[1]);
    if (o->type==N_QUERY) return n_issue(o,slot,a);
    if (o->type>=N_DECL) {
        if (!a[2]) return BAD;
        u32 size=o->bytes/(o->type==N_DECL ? 8u : 1u);
        if (a[1] && rd32(a[2])<size) return BAD;
        if (a[1]) memcpy(w_ptr(a[1],o->bytes,1),w_ptr(o->data,o->bytes,0),o->bytes);
        wr32(a[2],size); return 0;
    }
    if (o->type==N_VOLUME && slot>=7) slot+=4;
    if (slot==7) { u32 old=s->priority; s->priority=a[1]; return old; }
    if (slot==8) return s->priority;
    if (slot==9) return 0;
    if (slot==10) return o->type-N_SURF+1;
    if (o->type==N_VB || o->type==N_IB) {
        if (slot==11) {
            /* Draw decodes the guest span before returning. DISCARD needs no
             * fence or reallocation, NOOVERWRITE leaves other ranges intact. */
            u32 stream=a[4]&0x3000;
            if (stream && (stream==0x3000 || !(s->usage&0x200) || (a[4]&16))) return BAD;
            if (o->locked || !w_span(a[3],4,1) || a[1]>=o->bytes || a[2]>o->bytes-a[1]) return BAD;
            wr32(a[3],o->data+a[1]); o->locked=a[4]&16 ? 3 : 1; return 0;
        }
        if (slot==12) return unlock(o);
        if (slot==13) {
            u32 d[]={s->format,o->type==N_VB ? 6u : 7u,s->usage,s->pool,o->bytes,o->flags};
            u32 n=o->type==N_VB ? 24 : 20;
            memcpy(w_ptr(a[1],n,1),d,n); return 0;
        }
    } else if (o->type==N_SURF || o->type==N_VOLUME) {
        if (slot==11) return n_get(s->parent ? s->parent : nine.device,a[2]);
        if (slot==12) return desc(a[1],*s,o->type==N_VOLUME);
        if (slot==13) return lock(o,*s,o->data,a[1],a[2],o->type==N_VOLUME,a[3]);
        if (slot==14) return unlock(o);
    } else {
        if (slot==11) { if (s->pool!=1) return 0; u32 old=s->lod; s->lod=a[1]<s->levels ? a[1] : s->levels-1; return old; }
        if (slot==12) return s->lod;
        if (slot==13) return s->levels;
        if (slot==14) return !(s->usage&N_AUTOMIP) || a[1]==2 ? 0 : UNSUP;
        if (slot==15) return s->usage&N_AUTOMIP ? 2 : 0;
        if (slot==16) {
            /* A current RTV cannot be sampled. Defer the hint in that
             * case until the next texture bind, after the target switch. */
            if ((s->usage&N_AUTOMIP) && g_gfx.dev && !o->locked && nine.target &&
                n_obj(nine.target)->d3d9.parent!=o->va) {
                extern FFTexture n_cache[W_OBJECTS];
                ID3D11DeviceContext_OMSetRenderTargets(g_gfx.ctx,0,NULL,NULL);
                if (!n_resident_texture(o,n_cache+(o-w_objects))) return BAD;
            }
            return 0;
        }
        if (slot==20) {
            u32 key=o->type==N_CUBE ? a[1]*16+a[2] : a[1];
            if ((o->type==N_CUBE && (a[1]>=6 || a[2]>=s->levels)) || key!=s->owner) return BAD;
            return unlock(o);
        }
        if (slot==21) { ++s->generation; return 0; }
        if (slot<17) return UNSUP;
        u32 cube=o->type==N_CUBE && slot!=17;
        Image9 m;
        u32 p=n_sub(o,a[1+cube],cube ? a[1] : 0,&m);
        if (!p) return BAD;
        if (slot==17) return desc(a[2],m,o->type==N_VTEX);
        if (slot==18) {
            if (!w_span(a[2+cube],4,1)) return BAD;
            WObject *view=w_create(o->type==N_VTEX ? N_VOLUME : N_SURF,a[2+cube]);
            view->data=p; view->bytes=n_slice(m)*m.d;
            view->d3d9=m; view->d3d9.levels=1; view->d3d9.parent=o->va;
            ++o->refs; return 0;
        }
        if (slot==19) {
            u32 hr=lock(o,m,p,a[2+cube],a[3+cube],o->type==N_VTEX,a[4+cube]);
            if (!hr) s->owner=cube ? a[1]*16+a[2] : a[1];
            return hr;
        }
    }
    return UNSUP;
}

u32 n_create(u32 slot,const u32 *a)
{
    switch (slot) {
    case 23: return n_image(N_TEX,a[1],a[2],1,a[3],a[4],a[5],a[6],a[7]);
    case 24: return n_image(N_VTEX,a[1],a[2],a[3],a[4],a[5],a[6],a[7],a[8]);
    case 25: return n_image(N_CUBE,a[1],a[1],1,a[2],a[3],a[4],a[5],a[6]);
    case 26: case 27: {
        if (slot==27 && a[3]!=101 && a[3]!=102) return BAD;
        u32 hr=n_allocate(slot==26 ? N_VB : N_IB,a[1],a[5]);
        if (hr) return hr;
        WObject *o=n_obj(rd32(a[5]));
        o->d3d9.format=slot==26 ? 100 : a[3]; o->flags=a[3];
        o->d3d9.pool=a[4]; o->d3d9.usage=a[2]; return 0;
    }
    case 28: case 29:
        if (a[4] || a[5]) return UNSUP;
        return n_image(N_SURF,a[1],a[2],1,1,slot-27,a[3],0,a[7]);
    case 36: return n_image(N_SURF,a[1],a[2],1,1,0,a[3],a[4],a[5]);
    default: return UNSUP;
    }
}
