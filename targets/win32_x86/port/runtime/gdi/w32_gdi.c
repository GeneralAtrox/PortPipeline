#include "dc.h"
static Bitmap maps[64];
static Palette palettes[64];
static DC contexts[128];
static u32 serial,allocated[64],initialized;
LOGFONTA g_fonts[64];
static u16 ramp[768];
static void state(Snapshot *s)
{
    g_state(s); g_font_state(s); SAVE(g_fonts); SAVE(allocated); SAVE(initialized); SAVE(ramp);
    SAVE(maps); SAVE(palettes); SAVE(contexts); SAVE(serial);
}
const WPack w_pack_gdi={.state=state,.close=g_close};
Bitmap *g_bitmap(u32 id)
{
    for (u32 i=0;i<64;++i) if (id==maps[i].id) return maps+i;
    return NULL;
}
Palette *g_palette(u32 id)
{
    for (u32 i=0;i<64;++i) if (id==palettes[i].id) return palettes+i;
    return NULL;
}

DC *g_context(u32 id)
{
    DC *free_dc=NULL;
    int memory=(id&0xff000000)==DC_MEMORY;
    if (!id || (!memory && !w_screen_dc(id))) return NULL;
    for (u32 i=0;i<128;++i) {
        DC *dc=contexts+i;
        if (dc->id==id) return dc;
        if (!dc->id || ((dc->id&0xff000000)!=DC_MEMORY && !w_screen_dc(dc->id))) free_dc=dc;
    }
    if (!free_dc || memory) return NULL;
    g_discard(free_dc); *free_dc=DEFAULT_DC(id,0);
    return free_dc;
}

static int selected(u32 id)
{
    for (u32 i=0;i<128;++i) {
        DC *dc=contexts+i;
        if (dc->id && (dc->bitmap==id || dc->palette==id || dc->font==id) &&
            ((dc->id&0xff000000)==DC_MEMORY || w_screen_dc(dc->id))) return 1;
    }
    return 0;
}

static u32 table(Bitmap *b,u32 first,u32 n,u32 p)
{
    if (!b || b->bytes!=1 || first>=256) return 0;
    if (n>256-first) n=256-first;
    for (u32 i=0;i<n;++i) {
        u8 *dst=b->colors+(first+i)*4;
        const u8 *src=w_ptr(p+4*i,4,0);
        dst[0]=src[2]; dst[1]=src[1]; dst[2]=src[0]; dst[3]=0;
    }
    return n;
}

static u32 dib(const u32 *a)
{
    u32 h=a[1],size=rd32(h),width=rd32(h+4),height=rd32(h+8),bits=rd16(h+14);
    int down=(s32)height<0;
    if (down) height=0-height;
    if (size!=40 || !width || !height || width>4096 || height>4096 || rd16(h+12)!=1 ||
        (bits!=8 && bits!=24 && bits!=32) || rd32(h+16) || a[2] || !a[3] || a[4] || a[5]) return w_error(87);
    Bitmap *b=g_bitmap(0);
    if (!b) return w_error(8);
    memset(b,0,sizeof *b);
    b->width=width; b->height=height; b->bytes=bits/8; b->down=(u32)down;
    b->pitch=(width*b->bytes+3)&~3u;
    u32 args[]={64,b->pitch*height};
    b->bits=w_heap(A_GlobalAlloc,args);
    if (!b->bits) return 0;
    if (bits==8) table(b,0,rd32(h+32) ? rd32(h+32) : 256,h+40);
    wr32(a[3],b->bits);
    return b->id=DC_BITMAP+(++serial);
}

static int clip(s64 *src,s64 *dst,s64 *len,u32 limit)
{
    s64 cut=*src<*dst ? -*src : -*dst;
    if (cut>0) { *src+=cut; *dst+=cut; *len-=cut; }
    if (*src+*len>limit) *len=limit-*src;
    if (*dst+*len>limit) *len=limit-*dst;
    return *len>0;
}

static u32 blit(const u32 *a)
{
    DC *dc=g_context(a[5]);
    Bitmap *b=dc && dc->bitmap ? g_bitmap(dc->bitmap) : NULL;
    if (!b || b->bytes==3 || a[8]!=0xcc0020 || !w_screen_dc(a[0])) return w_error(87);
    s64 sx=(s32)a[6],sy=(s32)a[7],dx=(s32)a[1],dy=(s32)a[2],w=(s32)a[3],h=(s32)a[4];
    if (!clip(&sx,&dx,&w,b->width) || !clip(&sy,&dy,&h,b->height)) return 1;
    int partial=w!=b->width || h!=b->height;
    u32 row=b->width*(partial ? 4 : b->bytes);
    u8 *pixels=calloc(b->height,row);
    if (!pixels) return w_error(8);
    if (partial && w_display.width==b->width && w_display.height==b->height)
        memcpy(pixels,w_display.pixels,row*b->height);
    const u8 *bits=w_ptr(b->bits,b->pitch*b->height,0);
    for (u32 i=0;i<h;++i) {
        u32 y=(u32)sy+i;
        if (!b->down) y=b->height-1-y;
        u8 *dst=pixels+((u32)dy+i)*row;
        const u8 *src=bits+y*b->pitch+(u32)sx*b->bytes;
        if (partial && b->bytes==1) {
            for (u32 x=0;x<w;++x) {
                const u8 *rgb=b->colors+src[x]*4;
                u8 *out=dst+((u32)dx+x)*4;
                out[0]=rgb[2]; out[1]=rgb[1]; out[2]=rgb[0];
            }
        } else memcpy(dst+(u32)dx*b->bytes,src,(size_t)w*b->bytes);
    }
    w_present_dib(b->bits,b->width,b->height,pixels,!partial && b->bytes==1 ? b->colors : NULL);
    free(pixels);
    return 1;
}


int g_font_id(u32 id)
{
    return id-0x64000000u<64 && allocated[id-0x64000000u];
}

static u32 make_font(WApi api,const u32 *a)
{
    for (u32 i=0;i<64;++i) if (!allocated[i]) {
        LOGFONTA *f=g_fonts+i;
        if (api==A_CreateFontIndirectA) memcpy(f,w_ptr(a[0],sizeof *f,0),sizeof *f);
        else {
            memset(f,0,sizeof *f); memcpy(f,a,20);
            for (u32 j=0;j<8;++j) ((BYTE *)f)[20+j]=(BYTE)a[5+j];
            if (a[13]) strncpy_s(f->lfFaceName,sizeof f->lfFaceName,w_str(a[13]),_TRUNCATE);
        }
        f->lfFaceName[31]=0; allocated[i]=1; return 0x64000000u+i;
    }
    return w_error(8);
}

static u32 text_call(DC *dc,WApi api,const u32 *a)
{
    Bitmap *b=g_bitmap(dc->bitmap);
    u32 n=api==A_GetTextExtentPoint32W ? a[2] : api==A_ExtTextOutW ? a[6] : 0;
    if (n>65536) return w_error(87);
    const WCHAR *str=n ? (const WCHAR *)w_ptr(api==A_ExtTextOutW ? a[5] : a[1],n*2,0) : L"";
    RECT rect;
    if (api==A_ExtTextOutW && a[4]) memcpy(&rect,w_ptr(a[4],16,0),16);
    const int *dx=NULL;
    if (api==A_ExtTextOutW && n && a[7]) dx=(int *)w_ptr(a[7],n*(a[3]&ETO_PDY ? 8 : 4),0);
    g_font_media(); HDC h=CreateCompatibleDC(NULL);
    if (!h) return w_error(8);
    HFONT f=g_font_id(dc->font) ? CreateFontIndirectA(g_fonts+(dc->font-0x64000000u)) : NULL;
    HGDIOBJ old=f ? SelectObject(h,f) : NULL;
    int ok=0;
    if (api==A_GetTextExtentPoint32W) {
        SIZE size;
        ok=GetTextExtentPoint32W(h,str,(int)n,&size);
        if (ok) memcpy(w_ptr(a[3],8,1),&size,8);
    } else if (api==A_GetTextMetricsA) {
        TEXTMETRICA m;
        ok=GetTextMetricsA(h,&m);
        if (ok) memcpy(w_ptr(a[1],sizeof m,1),&m,sizeof m);
    } else if (b && b->id && b->bytes==4) {
        BITMAPINFO info={0}; void *bits=NULL;
        info.bmiHeader.biSize=40;
        info.bmiHeader.biWidth=(LONG)b->width;
        info.bmiHeader.biHeight=b->down ? -(LONG)b->height : (LONG)b->height;
        info.bmiHeader.biPlanes=1; info.bmiHeader.biBitCount=32;
        HBITMAP image=CreateDIBSection(h,&info,DIB_RGB_COLORS,&bits,NULL,0);
        if (image) {
            HGDIOBJ prior=SelectObject(h,image);
            u32 size=b->pitch*b->height;
            u8 *pixels=w_ptr(b->bits,size,1);
            memcpy(bits,pixels,size);
            SetTextColor(h,dc->color); SetBkColor(h,dc->bg); SetTextAlign(h,dc->align);
            ok=ExtTextOutW(h,(int)a[1],(int)a[2],a[3],a[4] ? &rect : NULL,str,n,dx);
            GdiFlush(); memcpy(pixels,bits,size);
            SelectObject(h,prior); DeleteObject(image);
        }
    }
    if (f) { SelectObject(h,old); DeleteObject(f); }
    DeleteDC(h);
    return (u32)ok;
}

static u32 object_info(const u32 *a)
{
    if (g_font_id(a[0])) {
        if (a[2] && a[1]<sizeof(LOGFONTA)) return 0;
        if (a[2]) memcpy(w_ptr(a[2],sizeof(LOGFONTA),1),g_fonts+(a[0]-0x64000000u),sizeof(LOGFONTA));
        return sizeof(LOGFONTA);
    }
    Bitmap *b=a[0] ? g_bitmap(a[0]) : NULL;
    if (!b || (a[2] && a[1]<24)) return 0;
    u32 data[]={0,b->width,b->height,b->pitch,1|(b->bytes<<19),b->bits};
    if (a[2]) memcpy(w_ptr(a[2],24,1),data,24);
    return 24;
}

static u32 bits(const u32 *a)
{
    Bitmap *b=a[1] ? g_bitmap(a[1]) : NULL;
    if (!b || !a[5] || rd32(a[5])<40 || a[2]>=b->height || a[6]) return 0;
    int down=(s32)rd32(a[5]+8)<0;
    if (a[4] && rd16(a[5]+14)!=b->bytes*8) return 0;
    u32 desc[]={40,b->width,down ? 0-b->height : b->height,1|(b->bytes<<19),0,b->pitch*b->height,0,0,0,0};
    memcpy(w_ptr(a[5],40,1),desc,40);
    if (!a[4]) return b->height;
    u32 n=a[3]<b->height-a[2] ? a[3] : b->height-a[2];
    for (u32 i=0;i<n;++i) {
        u32 j=i+a[2];
        if (down!=(int)b->down) j=b->height-1-j;
        memmove(w_ptr(a[4]+i*b->pitch,b->pitch,1),w_ptr(b->bits+j*b->pitch,b->pitch,0),b->pitch);
    }
    return n;
}

static u32 stretch(DC *dc,const u32 *a)
{
    DC *from=g_context(a[5]);
    Bitmap *src=from && from->bitmap ? g_bitmap(from->bitmap) : NULL;
    Bitmap *dst=dc->bitmap ? g_bitmap(dc->bitmap) : NULL;
    if (!src || src->bytes==3 || src==dst || a[10]!=0xcc0020 || !a[3] || !a[4] || !a[8] || !a[9] ||
        a[3]>4096 || a[4]>4096 || a[6]>=src->width || a[7]>=src->height ||
        a[8]>src->width-a[6] || a[9]>src->height-a[7]) return w_error(87);
    u32 w=dst ? dst->width : w_width,h=dst ? dst->height : w_height;
    if (!w || w>4096 || !h || h>4096 || (dst && dst->bytes!=4)) return w_error(87);
    u32 *frame=dst ? (u32 *)w_ptr(dst->bits,dst->pitch*h,1) : calloc((size_t)w*h,4);
    if (!frame) return w_error(8);
    if (!dst && w_display.width==w && w_display.height==h) memcpy(frame,w_display.pixels,w*h*4);
    for (u32 y=0;y<a[4];++y) for (u32 x=0;x<a[3];++x) {
        u32 dx=a[1]+x,dy=a[2]+y,sx=a[6]+x*a[8]/a[3],sy=a[7]+y*a[9]/a[4];
        if (dx>=w || dy>=h) continue;
        if (dst && !dst->down) dy=h-dy-1;
        if (!src->down) sy=src->height-sy-1;
        u32 p=src->bits+sy*src->pitch+sx*src->bytes;
        if (src->bytes==4) frame[dy*w+dx]=rd32(p);
        else {
            const u8 *rgb=src->colors+4*rd8(p);
            frame[dy*w+dx]=((u32)rgb[0]<<16)|((u32)rgb[1]<<8)|rgb[2];
        }
    }
    if (!dst) { w_present_dib(src->bits,w,h,(u8 *)frame,NULL); free(frame); }
    return 1;
}

u32 w_gdi(WApi api,const u32 *a)
{
    if (api==A_AddFontMemResourceEx || api==A_RemoveFontMemResourceEx) return g_memory_font(api,a);
    if (api==A_EnumFontFamiliesExA) return 0;
    if (api==A_CreateMetaFileA || api==A_PlayMetaFile || api==A_EnumMetaFile ||
        api==A_PlayMetaFileRecord || (a[0]>>24)==0x66) return g_metafile(api,a);
    if (api==A_CreateDCA) api=A_CreateICA;
    if (api==A_CreateFontA || api==A_CreateFontIndirectA) return make_font(api,a);
    if (api==A_GetObjectA) return object_info(a);
    if (api==A_CreateCompatibleDC || api==A_CreateICA) {
        if (api!=A_CreateICA && a[0] && !g_context(a[0])) return w_error(6);
        for (u32 i=0;i<128;++i) if (!contexts[i].id) {
            contexts[i]=DEFAULT_DC(DC_MEMORY+(++serial),DC_DEFAULT_BITMAP);
            return contexts[i].id;
        }
        return w_error(8);
    }
    if (api==A_CreateDIBSection) return dib(a);
    if (api==A_CreatePalette) {
        Palette *p=g_palette(0);
        u32 n=rd16(a[0]+2);
        if (!p || !n || n>256 || rd16(a[0])!=0x300) return w_error(87);
        p->count=n;
        memcpy(p->entries,w_ptr(a[0]+4,n*4,0),n*4);
        return p->id=DC_PALETTE+(++serial);
    }
    if (api==A_DeleteObject) {
        if (!a[0] || selected(a[0])) return w_error(170);
        if (g_font_id(a[0])) { allocated[a[0]-0x64000000u]=0; return 1; }
        Bitmap *b=g_bitmap(a[0]);
        Palette *p=g_palette(a[0]);
        if (b) { w_heap(A_GlobalFree,&b->bits); b->id=0; return 1; }
        if (p) { p->id=0; return 1; }
        return g_extra(api,a,NULL);
    }
    DC *dc=g_context(a[0]);
    if (!dc && api!=A_CreateCompatibleBitmap) return g_extra(api,a,NULL);
    if (w_has_gl && (api==A_SwapBuffers || api==A_GetPixelFormat || api==A_ChoosePixelFormat ||
                     api==A_DescribePixelFormat || api==A_SetPixelFormat)) return w_gl_format(api,a);
    switch (api) {
    case A_SetTextAlign: case A_SetTextColor: case A_SetBkColor: case A_SetStretchBltMode: case A_SetMapMode: {
        u32 *v=api==A_SetTextAlign ? &dc->align : api==A_SetTextColor ? &dc->color :
            api==A_SetBkColor ? &dc->bg : api==A_SetStretchBltMode ? &dc->stretch : &dc->map;
        u32 old=*v; *v=a[1]; return old;
    }
    case A_GetDeviceGammaRamp: case A_SetDeviceGammaRamp:
        if (!initialized) {
            for (u32 i=0;i<768;++i) ramp[i]=(u16)((i%256)*257);
            initialized=1;
        }
        if (api==A_SetDeviceGammaRamp) memcpy(ramp,w_ptr(a[1],sizeof ramp,0),sizeof ramp);
        else memcpy(w_ptr(a[1],sizeof ramp,1),ramp,sizeof ramp);
        return 1;
    case A_GetDIBits: return bits(a);
    case A_GetPixel: case A_SetPixel: {
        Bitmap *b=dc->bitmap ? g_bitmap(dc->bitmap) : NULL;
        if (!b || b->bytes!=4 || a[1]>=b->width || a[2]>=b->height) return UINT32_MAX;
        u32 p=b->bits+4*a[1]+b->pitch*(b->down ? a[2] : b->height-1-a[2]);
        u32 v=api==A_SetPixel ? a[3] : rd32(p),rgb=((v&255)<<16)|(v&0xff00)|((v>>16)&255);
        if (api==A_SetPixel) { wr32(p,rgb); return v; }
        return rgb;
    }
    case A_CreateCompatibleBitmap: {
        u32 p=w_thread->cpu.esp-48;
        memset(w_ptr(p,44,1),0,44); wr32(p,40); wr32(p+4,a[1]); wr32(p+8,a[2]); wr32(p+12,0x200001);
        u32 args[]={0,p,0,p+40,0,0}; return dib(args);
    }
    case A_GetTextExtentPoint32W: case A_ExtTextOutW: case A_GetTextMetricsA: return text_call(dc,api,a);
    case A_DeleteDC:
        if (!dc->bitmap || dc->borrowed) return w_error(6);
        g_discard(dc); dc->id=0; return 1;
    case A_SelectObject: {
        if (a[1]==0x1000d || g_font_id(a[1])) { u32 current=dc->font; dc->font=a[1]; return current; }
        if ((a[1]>>24)==0x65 || (a[1]>=0x10000 && a[1]<0x10015)) return g_extra(api,a,dc);
        if (dc->borrowed) return 0;
        u32 old=dc->bitmap;
        if (!old || !a[1] || (a[1]!=DC_DEFAULT_BITMAP && (!g_bitmap(a[1]) || (old!=a[1] && selected(a[1])))))
            return w_error(87);
        dc->bitmap=a[1]; return old;
    }
    case A_SelectPalette: {
        if (!a[1] || (a[1]!=DC_DEFAULT_PALETTE && !g_palette(a[1]))) return w_error(6);
        u32 old=dc->palette; dc->palette=a[1]; return old;
    }
    case A_RealizePalette: {
        Palette *p=g_palette(dc->palette);
        return p ? p->count : 0;
    }
    case A_SetSystemPaletteUse: {
        u32 old=dc->use; dc->use=a[1]; return old;
    }
    case A_SetDIBColorTable: return dc->bitmap ? table(g_bitmap(dc->bitmap),a[1],a[2],a[3]) : 0;
    case A_StretchBlt: return stretch(dc,a);
    case A_BitBlt: return dc->bitmap ? g_render(api,a,dc) : blit(a);
    case A_GetDeviceCaps:
        switch (a[1]) {
        case 8: case 10: case 12: case 116: return w_display_cap(a[1],dc->borrowed ? 8 : 32);
        case 104: return 256;
        case 106: return 20;
        case 14: return 1;
        case 38: return 0x801;
        case 88: case 90: return 96;
        default: return 0;
        }
    case A_SwapBuffers: case A_GetPixelFormat: return api==A_SwapBuffers ? 0 : dc->format;
    case A_ChoosePixelFormat: return a[1] && rd16(a[1])==40 ? 1 : w_error(87);
    case A_DescribePixelFormat:
        if (a[1]!=1) return 0;
        if (a[3] && a[2]<40) return w_error(122);
        if (a[3]) memcpy(w_ptr(a[3],40,1),&(PIXELFORMATDESCRIPTOR){
            .nSize=40,.nVersion=1,.dwFlags=0x25,.cColorBits=32,.cDepthBits=24,.cStencilBits=8},40);
        return 1;
    case A_SetPixelFormat: return dc->format || a[1]!=1 ? w_error(2000) : (dc->format=1);
    default: return g_extra(api,a,dc);
    }
}

u32 w_surface_dc(WObject *o,int acquire)
{
    if (!acquire) {
        DC *dc=g_context(o->ddraw.dc);
        if (!dc || dc->borrowed!=o->va) return 0;
        g_bitmap(dc->bitmap)->id=0;
        g_discard(dc); dc->id=o->ddraw.dc=0;
        return 1;
    }
    Bitmap *b=g_bitmap(0);
    if (!b) return 0;
    u32 zero=0,id=w_gdi(A_CreateCompatibleDC,&zero);
    DC *dc=g_context(id);
    if (!dc) return 0;
    *b=(Bitmap){DC_BITMAP+(++serial),o->ddraw.width,o->ddraw.height,o->ddraw.pitch,1,o->data,1,{0},{0}};
    u32 pal=o->ddraw.palette;
    if (!pal) for (u32 i=0;i<w_object_count;++i) {
        WObject *v=w_objects+i;
        if (v->refs && v->type==W_SURFACE && (v->flags&512)) pal=v->ddraw.palette;
    }
    if (pal) memcpy(b->colors,w_ptr(w_object(pal,W_PALETTE)->data,1024,0),1024);
    dc->bitmap=b->id; dc->borrowed=o->va;
    return o->ddraw.dc=id;
}
