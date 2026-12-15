#include "n64_gbi.h"

/* Keep a linear view of TMEM. Load and fetch cancel the odd-line word swap
 * when both use the tile's line stride. */
void texture_cmd(Tmem *t,u32 a,u32 b,u32 addr) {
    Tile *d=&t->tile[(b>>24)&7];
    u32 x=(a>>12)&4095,y=a&4095,u=(b>>12)&4095,v=b&4095;
    t->changed=1;
    switch (a>>24) {
    case 0xfd:
        t->image=addr;
        t->width=y+1;
        t->size=a>>19&3;
        break;
    case 0xf5:
        d->fmt=a>>21&7; d->size=a>>19&3;
        d->line=(a>>9&511)*(d->size==3?16:8); d->start=(a&511)*8;
        d->palette=b>>20&15;
        for (int i=0;i<2;i++,b>>=10) {
            d->wrap[i]=b>>8&3;
            d->mask[i]=b>>4&15;
            d->shift[i]=b&15;
        }
        break;
    case 0xf2:
        d->lo[0]=x; d->lo[1]=y;
        d->hi[0]=u; d->hi[1]=v;
        break;
    case 0xf0: {
        u32 count=(b>>14&1023)+1, first=(d->start/8)&255;
        u8 *p=span(t->image,count*2);
        if (p) for (u32 i=0;i<count && first+i<256;i++) t->palette[first+i]=be16(p+2*i);
        break;
    }
    case 0xf3: case 0xf4: {
        int block=(a>>24)==0xf3;
        if (!block && (u<x || v<y)) return;
        u32 rows=block?1:1+(v-y)/4;
        u32 cols=block?u+1:1+(u-x)/4;
        u32 bytes=((cols<<t->size)+1)/2;
        for (u32 i=0;i<rows;i++) {
            u32 offset=(((y/4+i)*t->width+x/4)<<t->size)/2;
            u32 dst=d->start+i*d->line;
            u8 *src=span(t->image+offset,bytes);
            if (src && dst<4096 && bytes<=4096-dst) {
                memcpy(t->bytes+dst,src,bytes);
                /* Zero-DXT blocks arrive with odd scanlines already exchanged. */
                memset(t->swapped+dst/8,block && !v,(bytes+7)/8);
            }
        }
        break;
    }
    }
}
u32 rgba16(u32 w) {
    u32 q=((w&0xf800)<<16)|((w&0x7c0)<<13)|((w&62)<<10);
    return q|((q>>5)&0x07070700)|((w&1)*255);
}
static u32 decode(Tmem *t,Tile *d,u32 i,u32 x,u32 y) {
    if ((y&1) && t->swapped[(i>>3)&511]) i^=d->size==3?8u:4u;
    u8 *p=t->bytes+(i&4095);
    u32 a=*p;
    if (!d->size) a=(a>>(x&1?0:4))&15;
    if (d->fmt==0 && d->size==3) return be32(p);
    if (d->fmt==0 && d->size==2) return rgba16(be16(p));
    if (d->fmt==2) {
        u32 pal=t->palette[a+(d->size?0:d->palette*16)];
        return t->tlut==3?(pal>>8)*0x01010100+(pal&255):rgba16(pal);
    }
    if (d->fmt==3) {
        if (!d->size) return (a>>1)*255/7*0x01010100+(a&1)*255;
        if (d->size==1) return (a>>4)*0x11111100+(a&15)*17;
        return a*0x01010100+p[1];
    }
    return (d->size?a:a*17)*0x01010101;
}
void texture_bind(Tmem *t,u32 id,Vertex *v) {
    Tile *d=&t->tile[id];
    static u32 base,w,h,last,extent[2];
    if (t->changed || last!=id) {
        last=id;
        /* The RDP clamps to the tile extent first and then wraps or mirrors
         * on 2^mask texels, so a clamped tile can still repeat inside its
         * extent. With no mask the coordinate only clamps. */
        for (int i=0;i<2;i++) extent[i]=1+((d->hi[i]-d->lo[i])&4095)/4;
        w=d->mask[0]?1u<<(d->mask[0]>10?10:d->mask[0]):extent[0];
        h=d->mask[1]?1u<<(d->mask[1]>10?10:d->mask[1]):extent[1];
        /* A clamped tile never reaches past its extent, so a mask wider than the
         * extent adds no texels. Decoding them would trip the size limits below. */
        if ((d->wrap[0]&2) && extent[0]<w) w=extent[0];
        if ((d->wrap[1]&2) && extent[1]<h) h=extent[1];
        /* Large atlases may specify the logical height of the whole font.
         * Only complete rows resident in the current bank can be sampled. */
        if (d->line && h>4096/d->line) h=4096/d->line;
        if (w && w<=8192 && w*h>8192) h=8192/w;
        if (!h || w*h>8192 || frame.used+w*h>MAX_TEXELS) { w=h=1; base=0; }
        else {
            base=frame.used;
            for (u32 y=0;y<h;y++)
                for (u32 x=0;x<w;x++)
                    frame.tex[frame.used++]=decode(t,d,d->start+y*d->line+((x<<d->size)/2),x,y);
        }
        t->changed=0;
    }
    v->base=base; v->w=w; v->h=h;
    /* Bits 0-3 mirror/clamp per axis; 4-15 and 16-27 the clamp extents. */
    u32 flags=d->wrap[0]|(d->wrap[1]<<2);
    if (!d->mask[0]) flags|=2;
    if (!d->mask[1]) flags|=8;
    u32 cw=extent[0]>4095?4095:extent[0],ch=extent[1]>4095?4095:extent[1];
    v->wrap=base?flags|(cw<<4)|(ch<<16):0;
    for (int i=0;i<2;i++) {
        int shift=(int)d->shift[i];
        v->uv[i]=ldexpf(v->uv[i],shift>10?16-shift:-shift)-(float)d->lo[i]*0.25f;
    }
}
