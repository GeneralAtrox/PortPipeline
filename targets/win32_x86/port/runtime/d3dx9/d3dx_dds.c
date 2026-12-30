/* Legacy DDS files, face-major mip chains and packed volume slices.
 * BC blocks stay as they are, or expand into the RGB format asked for. */
#include "d3d9/dx9.h"

static int level(WObject *o,u32 face,u32 mip,u32 w,u32 h,u32 d,u32 bc,u32 fmt,u32 key,u32 *p,u32 *left)
{
    u32 stride=bc ? (bc==1 ? 8u : 16u) : n_pitch(fmt,1);
    u32 step=bc ? 4 : 1;
    u64 bytes=(u64)((w+step-1)/step)*((h+step-1)/step)*d*stride;
    if (bytes>*left) return 0;
    u32 src=*p;
    *p+=(u32)bytes; *left-=(u32)bytes;
    Image9 m;
    u32 dst=n_sub(o,mip,face,&m);
    if (!dst) return 1;
    if (w!=m.w || h!=m.h || d!=m.d) return 0;
    if (n_bc(m.format)) {
        if (n_bc(m.format)!=bc || bytes!=(u64)n_slice(m)*d) return 0;
        memcpy(w_ptr(dst,(u32)bytes,1),w_ptr(src,(u32)bytes,0),(size_t)bytes);
        return 1;
    }
    FFImage img=n_pixels(m,dst,1);
    Image9 input={.format=fmt,.w=w,.h=h,.d=d,.pitch=w*stride};
    FFImage raw={0};
    if (!bc) raw=n_pixels(input,src,0);
    const u8 *s=w_ptr(src,(u32)bytes,0);
    for (u32 z=0;z<d;++z) for (u32 y=0;y<h;y+=step) for (u32 x=0;x<w;x+=step) {
        u32 pixels[16];
        if (bc) ff_block(s,bc,pixels); else pixels[0]=ff_unpack(&raw,s);
        s+=stride;
        for (u32 j=0;j<step && y+j<h;++j) for (u32 i=0;i<step && x+i<w;++i) {
            u32 value=pixels[j*step+i];
            u32 offset=(z*h+y+j)*m.pitch+(x+i)*(img.bits/8);
            n_pack(&img,(u8 *)img.pixels+offset,key && key==value ? 0 : value);
        }
    }
    return 1;
}

u32 x_filter(WObject *o,u32 first,u32 filter);
static u32 load_dds(const u32 *a,u32 type)
{
    u32 p=a[1],left=a[2],cube=type==N_CUBE,volume=type==N_VTEX;
    if (left<128 || !w_span(p,left,0) || rd32(p)!=0x20534444 || rd32(p+4)!=124 || rd32(p+76)!=32) return BAD;
    u32 w=rd32(p+16),h=rd32(p+12),d=volume ? rd32(p+24) : 1,levels=rd32(p+28);
    if (!levels) levels=1;
    if (levels>14 || !w || w>4096 || !h || h>4096 || !d || d>256 ||
        (cube && (w!=h || (rd32(p+112)&0xfe00)!=0xfe00))) return BAD;
    u32 i=5+volume-cube,format=a[i+2],bits=rd32(p+88),fmt=0,bc=0;
    if (rd32(p+80)&4) {
        u32 code=rd32(p+84);
        if ((code&0xffffff)!=0x545844 || (code>>24)<'1' || (code>>24)>'5') return UNSUP;
        bc=(code>>24)-'0';
    } else if (bits==32 && rd32(p+92)==0xff0000) fmt=rd32(p+104) ? 21 : 22;
    else if ((rd32(p+80)&0x20000) && rd32(p+92)==255 && (bits==8 || bits==16)) fmt=bits==8 ? 50 : 51;
    else if (bits==16) fmt=rd32(p+92)==0xf800 ? 23 : rd32(p+92)==0xf00 ? 26 : rd32(p+104) ? 25 : 24;
    else return UNSUP;
    u32 longest=w>h ? w : h,want=a[i]>=0xfffffffdu ? levels : a[i];
    if (d>longest) longest=d;
    if (!format || format>=0xfffffffdu) {
        /* The file's own format. A block format cannot hold a colour key,
         * and its missing levels cannot be filtered, so those expand. */
        int whole=!((w|h)&3) && !a[i+6] && ((want && want<=levels) || !(longest>>levels));
        format=!bc ? fmt : whole ? rd32(p+84) : 21;
    }
    if (n_bc(format)) {
        if (n_bc(format)!=bc || a[i+6]) return UNSUP;
    } else if ((format<21 || format>26) && format!=50 && format!=51) return UNSUP;
    u32 dims[]={w,h,d};
    for (u32 j=3;j<i;++j) if (a[j]<0xfffffffdu && a[j]!=dims[j-3]) return UNSUP;
    u32 out=a[i+9],mips=want;
    if (n_bc(format) && (!mips || mips>levels) && longest>>levels) return UNSUP;
    u32 hr=n_image(type,w,h,d,mips,a[i+1],format,a[i+3],out);
    if (hr) return hr;
    WObject *o=n_obj(rd32(out));
    if (a[i+7]) {
        u32 info[]={w,h,d,levels,bc ? rd32(p+84) : fmt,type-N_SURF+1,4};
        memcpy(w_ptr(a[i+7],28,1),info,28);
    }
    p+=128; left-=128;
    for (u32 f=0;f<(cube ? 6u : 1u);++f) {
        u32 x=w,y=h,z=d;
        for (u32 m=0;m<levels;++m) {
            if (!level(o,f,m,x,y,z,bc,fmt,a[i+6],&p,&left)) {
                w_release(o); wr32(out,0); return BAD;
            }
            if (x>1) x/=2;
            if (y>1) y/=2;
            if (z>1) z/=2;
        }
    }
    return levels<o->d3d9.levels ? x_filter(o,levels-1,a[i+5]) : 0;
}

/* A refused texture usually stops the game much later, so name it here. */
u32 x_dds(const u32 *a,u32 type)
{
    u32 hr=load_dds(a,type);
    if (hr && a[2]>=128 && w_span(a[1],128,0))
        port_log("D3DX refused DDS %08x: file %ux%u mips=%u fourcc=%08x bytes=%u, asked %ux%u mips=%u usage=%x format=%x pool=%u\n",
            hr,rd32(a[1]+16),rd32(a[1]+12),rd32(a[1]+28),rd32(a[1]+84),a[2],a[3],a[4],a[5],a[6],a[7],a[8]);
    return hr;
}
