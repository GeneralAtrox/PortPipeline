/* DD7 and its legacy primary probe share the RGB surface implementation.
 * Negative pitch surfaces retain the caller's logical first row. */
#include "dx7.h"

FFTexture dx_cache[W_OBJECTS];

/* DXT1 to DXT5, or 0. */
static u32 compressed(const WState_d3d7 *s)
{
    u32 code=(s->fourcc>>24)-'0';
    return (s->fourcc&0xffffff)==0x545844 && code>=1 && code<=5 ? code : 0;
}

static void describe(WObject *o,u32 p,u32 data)
{
    WState_d3d7 *s=&o->d3d7;
    u32 n=rd32(p)==108 ? 108 : 124;
    memset(w_ptr(p,n,1),0,n);
    wr32(p,n); wr32(p+4,(s->fourcc ? 0x81007u : 0x100fu)|(data ? 2048u : 0u)|(s->levels ? 0x20000u : 0u));
    wr32(p+8,s->height); wr32(p+12,s->width);
    wr32(p+16,(u32)s->pitch); wr32(p+24,s->levels); wr32(p+36,data);
    dx_format(p+72,s,!!(o->flags&DX_Z));
    wr32(p+104,o->flags);
    if (n==124) wr32(p+108,s->caps2);
}

static int storage(WObject *o,u32 addr,s32 pitch)
{
    WState_d3d7 *s=&o->d3d7;
    if (s->fourcc) { /* one linear run of 4x4 blocks */
        o->bytes=(s->width+3)/4*((s->height+3)/4)*(compressed(s)==1 ? 8 : 16);
        s->pitch=(s32)o->bytes;
        s->external=addr!=0;
        if (addr && !w_span(addr,o->bytes,1)) return 0;
        o->data=addr ? addr : dx_alloc(o->bytes);
        return o->data!=0;
    }
    u32 row=s->width*(s->bits/8);
    if (!pitch) pitch=(s32)((row+3)&~3u);
    u32 size=pitch<0 ? 0u-(u32)pitch : (u32)pitch;
    if (size<row || size>0x4000000u/s->height) return 0;
    s->pitch=pitch;
    o->bytes=size*s->height;
    if (addr) {
        s->external=1;
        u32 low=pitch<0 ? addr-size*(s->height-1) : addr;
        if (low>addr || !w_span(low,o->bytes-size+row,1)) return 0;
        o->data=addr;
    } else {
        if (pitch<0) return 0;
        o->data=dx_alloc(o->bytes);
    }
    return o->data!=0;
}

static int valid(const WState_d3d7 *s)
{
    if (s->fourcc) return compressed(s)!=0;
    if (s->bits==32)
        return s->mask[0]==0xff0000 && s->mask[1]==0xff00 && s->mask[2]==255 &&
            (!s->mask[3] || s->mask[3]==0xff000000u);
    if (s->bits!=16) return 0;
    return (s->mask[0]==0xf800 && s->mask[1]==0x7e0 && s->mask[2]==31 && !s->mask[3]) ||
        (s->mask[0]==0x7c00 && s->mask[1]==0x3e0 && s->mask[2]==31 && s->mask[3]==0x8000) ||
        (s->mask[0]==0xf00 && s->mask[1]==0xf0 && s->mask[2]==15 && s->mask[3]==0xf000);
}

/* Local surfaces share a 96 MB budget. System memory, managed textures and
 * the caller's own buffers are free, as on a real card. */
u32 dx_video_free(void)
{
    u32 left=DX_VIDEO_MEMORY;
    for (u32 i=0;i<w_object_count;++i) {
        const WObject *o=w_objects+i;
        if (!o->refs || o->type!=DX_SURFACE || (o->flags&0x800) || (o->d3d7.caps2&0x10) || o->d3d7.external) continue;
        if (o->bytes>left) return 0;
        left-=o->bytes;
    }
    return left;
}

u32 dx_create_surface(const u32 *a)
{
    u32 p=a[1];
    if (!p || !a[2] || a[3] || (rd32(p)!=108 && rd32(p)!=124)) return DX_INVALID;
    u32 flags=rd32(p+4),caps=rd32(p+104),primary=caps&DX_PRIMARY;
    WState_d3d7 s={0};
    s.width=primary ? w_width : rd32(p+12);
    s.height=primary ? w_height : rd32(p+8);
    if (!s.width || !s.height || s.width>4096 || s.height>4096) return DX_INVALID;
    if (rd32(p)==124) s.caps2=rd32(p+108);
    s.bits=flags&4096 ? rd32(p+84) : dx.bpp;
    if (caps&DX_Z) {
        if (s.bits!=16 && s.bits!=24 && s.bits!=32) return DX_INVALID;
    } else {
        if ((flags&4096) && (rd32(p+76)&4)) {
            s.fourcc=rd32(p+80); s.bits=0;
            if (primary) return DX_INVALID;
        } else if (flags&4096) {
            memcpy(s.mask,w_ptr(p+88,16,0),16);
            if (!(rd32(p+76)&1)) s.mask[3]=0;
        } else if (s.bits==16) { s.mask[0]=0xf800; s.mask[1]=0x7e0; s.mask[2]=31; }
        else { s.mask[0]=0xff0000; s.mask[1]=0xff00; s.mask[2]=255; }
        if (!valid(&s)) return DX_INVALID;
    }
    if (caps&DX_MIP) {
        u32 levels=1;
        for (u32 n=s.width|s.height;n>1;n>>=1) ++levels;
        s.levels=flags&0x20000 ? rd32(p+24) : levels;
        if (!s.levels) s.levels=levels;
        if (s.levels>levels) return DX_INVALID;
    }
    u32 addr=flags&2048 ? rd32(p+36) : 0;
    if ((flags&2048) && !addr) return DX_INVALID;
    WObject *root=w_create(DX_SURFACE,a[2]),*o=root;
    u32 backs=primary && (caps&16) ? rd32(p+20) : 0;
    if (backs>3) { w_release(root); wr32(a[2],0); return DX_INVALID; }
    for (;;) {
        o->flags=caps; o->bytes=0;
        o->d3d7=s;
        int full=!addr && !(caps&0x800) && !(s.caps2&0x10) &&
            dx_video_free()<s.width*s.height*(s.fourcc ? 8 : s.bits)/8;
        if (full || !storage(o,addr,addr && (flags&8) ? (s32)rd32(p+16) : 0)) {
            w_release(root); wr32(a[2],0); return full ? DX_NO_VIDEO_MEMORY : DX_OOM;
        }
        if (backs) {
            --backs; caps=(caps&~(DX_PRIMARY|32u))|4;
        } else if (s.levels>1) {
            --s.levels;
            if (s.width>1) s.width/=2;
            if (s.height>1) s.height/=2;
        } else break;
        addr=0;
        WObject *child=w_create(DX_SURFACE,0);
        child->owned=1;
        o->d3d7.child=child->va;
        o=child;
    }
    return 0;
}

void dx_drop_surface(WObject *o)
{
    WState_d3d7 *s=&o->d3d7;
    ff_release(dx_cache+(o-w_objects));
    if (s->child) {
        WObject *child=w_object(s->child,DX_SURFACE);
        child->owned=0;
        w_release(child);
    }
    dx_ref(&s->z,DX_SURFACE,0);
    dx_ref(&s->clipper,DX_CLIP,0);
    if (!s->external) dx_free(o->data);
}

/* A guest-owned buffer can be remapped between COM calls. Validate the
 * entire address range, including intervening pages, before host access. */
u8 *dx_pixels(WObject *o,int write)
{
    WState_d3d7 *s=&o->d3d7;
    if (s->fourcc) return w_ptr(o->data,o->bytes,write);
    u32 stride=o->bytes/s->height,offset=s->pitch<0 ? o->bytes-stride : 0;
    u32 span=o->bytes-stride+s->width*(s->bits/8);
    return w_ptr(o->data-offset,span,write)+offset;
}

/* Two whole mip chains fit in the ring, so a draw's expanded levels stay
 * valid until it is submitted. */
static struct { u32 *p; size_t held; } expanded[32];

void dx_surface_close(void)
{
    for (u32 i=0;i<32;++i) free(expanded[i].p);
    memset(expanded,0,sizeof expanded);
}

static FFImage expand(WObject *o)
{
    static u32 next;
    WState_d3d7 *s=&o->d3d7;
    u32 bc=compressed(s),w=s->width,h=s->height,k=next++%32;
    size_t size=(size_t)w*h*4;
    if (size>expanded[k].held) {
        u32 *more=realloc(expanded[k].p,size);
        if (!more) w_fail("no memory for a compressed texture",o->va);
        expanded[k].p=more; expanded[k].held=size;
    }
    const u8 *src=dx_pixels(o,0);
    u32 *dst=expanded[k].p;
    for (u32 y=0;y<h;y+=4) for (u32 x=0;x<w;x+=4) {
        u32 pixels[16];
        ff_block(src,bc,pixels);
        src+=bc==1 ? 8 : 16;
        for (u32 j=0;j<4 && y+j<h;++j) for (u32 i=0;i<4 && x+i<w;++i)
            dst[(y+j)*w+x+i]=pixels[j*4+i];
    }
    return (FFImage){w,h,32,{0xff0000,0xff00,255,0xff000000u},s->generation,(s32)w*4,(const u8 *)dst};
}

FFImage dx_image(WObject *o)
{
    WState_d3d7 *s=&o->d3d7;
    if (s->fourcc) return expand(o);
    FFImage img={s->width,s->height,s->bits,{0},s->generation,s->pitch,dx_pixels(o,0)};
    memcpy(img.mask,s->mask,16);
    return img;
}

int dx_bind(FFDraw *d,u32 k,WObject *s,FFImage *chain)
{
    if (s->flags&DX_Z) return 0;
    d->texture[k]=dx_cache+(s-w_objects);
    d->address[k]=s->data;
    d->image[k]=chain;
    const FFTexture *t=d->texture[k];
    int reuse=t->srv && !g_scrub_pick_active && t->width==s->d3d7.width &&
        t->height==s->d3d7.height && t->levels==(s->d3d7.levels ? s->d3d7.levels : 1);
    int changed=!reuse;
    u32 n=0;
    for (;;) {
        if (s->locked || s->d3d7.lost || n==14) return 0;
        /* lpSurface writers need not call Lock/Unlock. */
        if (s->d3d7.external) ++s->d3d7.generation;
        if (reuse && n<t->levels && t->generation[n]==s->d3d7.generation) {
            /* An unchanged mip needs only its key, even on a partial upload. */
            chain[n].width=s->d3d7.width; chain[n].height=s->d3d7.height;
            chain[n].generation=s->d3d7.generation;
        } else {
            chain[n]=dx_image(s);
            changed=1;
        }
        ++n;
        if (s->d3d7.levels<=1) break;
        s=w_object(s->d3d7.child,DX_SURFACE);
    }
    return !changed || ff_upload(d->texture[k],chain,n);
}

u32 dx_surface(WObject *o,u32 slot,const u32 *a)
{
    WState_d3d7 *s=&o->d3d7;
    switch (slot) {
    case 0: return w_query(o,a,w_guid(a[1],dx_ids[ID_S3]) ||
        w_guid(a[1],dx_ids[ID_S4]) || w_guid(a[1],dx_ids[ID_S7]));
    case 3:
        if (!a[1] || !(w_object(a[1],DX_SURFACE)->flags&DX_Z) || (o->flags&DX_Z)) return DX_INVALID;
        dx_ref(&s->z,DX_SURFACE,a[1]); return 0;
    case 5: return dx_blit(o,a);
    case 11: {
        u32 va=a[1] ? a[1] : s->child;
        if (!(o->flags&DX_PRIMARY) || !va) return DX_INVALID;
        return s->lost ? DX_LOST : dx_present(w_object(va,DX_SURFACE));
    }
    case 12: {
        u32 caps=rd32(a[1]),va=caps&DX_Z ? s->z : s->child;
        if (!va || !a[2]) return 0x887600ffu;
        WObject *child=w_object(va,DX_SURFACE);
        if ((child->flags&caps)!=caps) return 0x887600ffu;
        ++child->refs; wr32(a[2],va); return 0;
    }
    case 14: wr32(a[1],o->flags); return 0;
    case 21: dx_format(a[1],s,!!(o->flags&DX_Z)); return 0;
    case 22: describe(o,a[1],0); return 0;
    case 24: return s->lost ? DX_LOST : 0;
    case 25: {
        if (s->lost) return DX_LOST;
        if (o->locked || !a[2] || (o->flags&DX_Z)) return DX_INVALID;
        u32 p=a[1],x=p ? rd32(p) : 0,y=p ? rd32(p+4) : 0;
        if (p && (x>=rd32(p+8) || y>=rd32(p+12) || rd32(p+8)>s->width || rd32(p+12)>s->height))
            return DX_INVALID;
        if (dx.target==o->va && !dx_readback(o)) return DX_FAIL;
        if (s->fourcc && p && (x || y)) return DX_INVALID;
        describe(o,a[2],o->data+y*(u32)s->pitch+x*(s->bits/8));
        o->locked=1+(a[3]&16);
        return 0;
    }
    case 27: s->lost=0; return 0;
    case 28: dx_ref(&s->clipper,DX_CLIP,a[1]); return 0;
    case 29: /* source colour key, one colour or an RGB range */
        if ((a[1]&~1u)!=8 || (a[2] && !w_span(a[2],8,0))) return DX_INVALID;
        s->keyed=a[2]!=0;
        if (a[2]) { s->key[0]=rd32(a[2]); s->key[1]=a[1]&1 ? rd32(a[2]+4) : s->key[0]; }
        return 0;
    case 32: {
        if (!o->locked) return DX_INVALID;
        int written=o->locked==1;
        o->locked=0;
        if (written) {
            ++s->generation;
            u32 rect[]={0,0,s->width,s->height};
            if (dx.target==o->va && !dx_copy_to_target(o,rect,rect)) return DX_FAIL;
        }
        return 0;
    }
    default: return DX_INVALID;
    }
}
