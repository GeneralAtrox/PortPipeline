/* Headless guest DC. Pens and pixel operations share a lazy RGB backing
   surface. Fonts supply deterministic cell metrics, no host font loading. */
#include "extensions.h"
#include <windows.h>
#include <math.h>
enum { PEN=1, FONT, REGION, MEMORY_FONT, POLY, WIDTH=1280, HEIGHT=720 };
typedef struct Object {
    u32 kind,handle;
    union { LOGPEN pen; LOGFONTW font; struct { RECT r; LONG x,y; } region;
            struct {u64 points;u32 count,fill;} poly; };
} Object;
typedef struct Drawing {
    u32 serial,background,alignment,initialized;
    u64 pixels,pen,font;
    POINT position;
    Object objects[128];
} Drawing;
static Object *lookup(Drawing *g,u64 handle)
{
    if(handle) for(int i=0;i<128;i++) if(g->objects[i].handle==handle) return g->objects+i;
    return NULL;
}
static Object *create(Drawing *g,u32 kind)
{
    for(int j=0;j<128;j++){
        Object *o=g->objects+j;
        if(o->kind) continue;
        o->kind=kind;o->handle=0x68000000+(++g->serial&0xffffff);return o;
    }
    return NULL;
}
static u64 object(Machine *m,Object *o,int wide)
{
    if(!o || (o->kind!=FONT && o->kind!=PEN)) return 0;
    u32 n=o->kind==PEN?sizeof(LOGPEN):wide?sizeof(LOGFONTW):sizeof(LOGFONTA);
    if(!A(2)) return n;
    if(U(1)<n) return 0;
    if(o->kind==PEN) memcpy(M(A(2),n),&o->pen,n);
    else if(wide) memcpy(M(A(2),n),&o->font,n);
    else{
        LOGFONTA f={0};
        memcpy(&f,&o->font,offsetof(LOGFONTA,lfFaceName));
        WideCharToMultiByte(1252,0,o->font.lfFaceName,-1,f.lfFaceName,32,NULL,NULL);
        memcpy(M(A(2),n),&f,n);
    }
    return n;
}
static u64 pixel(Machine *m,Drawing *g,LONG x,LONG y,u32 color,int write)
{
    if((u32)x>=WIDTH || (u32)y>=HEIGHT) return CLR_INVALID;
    if(!g->pixels){
        if(!write) return 0;
        g->pixels=w_alloc(m,4*WIDTH*HEIGHT);
        if(!g->pixels) return CLR_INVALID;
    }
    u64 p=g->pixels+4ull*((u32)y*WIDTH+(u32)x);
    if(write) PUT(p,4,color&0xffffff);
    return GET(p,4);
}
static int line(Machine *m,Drawing *g,POINT a,POINT b)
{
    s64 dx=llabs((s64)b.x-a.x),dy=-llabs((s64)b.y-a.y);
    if(dx-dy>65536) return 0;
    Object *pen=lookup(g,g->pen);
    u32 color=pen?pen->pen.lopnColor:0;
    s64 err=dx+dy;
    while(a.x!=b.x || a.y!=b.y){
        pixel(m,g,a.x,a.y,color,1);
        s64 twice=err*2;
        if(twice>=dy){err+=dy;a.x+=a.x<b.x?1:-1;}
        if(twice<=dx){err+=dx;a.y+=a.y<b.y?1:-1;}
    }
    return 1;
}
static int inside(const RECT *r,LONG width,LONG height,LONG x,LONG y)
{
    if(x<r->left || x>=r->right || y<r->top || y>=r->bottom) return 0;
    double rx=min(fabs((double)width),(double)r->right-r->left)/2;
    double ry=min(fabs((double)height),(double)r->bottom-r->top)/2;
    if(!rx || !ry) return 1;
    double dx=max(0.0,rx-min(x+0.5-r->left,r->right-x-0.5))/rx;
    double dy=max(0.0,ry-min(y+0.5-r->top,r->bottom-y-0.5))/ry;
    return dx*dx+dy*dy<=1;
}
static u64 text(Machine *m,Drawing *g,const char *name)
{
    Object *f=lookup(g,g->font);
    s64 h=f?llabs(f->font.lfHeight):0,w=f?llabs(f->font.lfWidth):0;
    if(!h) h=16;
    if(!w) w=(h+1)/2;
    if(IS("GetTextExtentPoint32W")){
        if(!A(3) || U(2)>INT_MAX || (U(2) && !A(1))) return 0;
        PUT(A(3),4,w*U(2));PUT(A(3)+4,4,h);return 1;
    }
    u32 n=IS("TextOutW")?U(4):U(6);
    if(n>65535 || (n && !(IS("TextOutW")?A(3):A(5)))) return 0;
    if(g->alignment&TA_UPDATECP) g->position.x=(LONG)(g->position.x+w*n);
    return 1;
}
static int contains(Machine *m,const Object *o,LONG x,LONG y)
{
    const POINT *v=(const POINT *)R(o->poly.points,8ull*o->poly.count);
    int winding=0;
    for(u32 i=0,j=o->poly.count-1;i<o->poly.count;j=i++){
        if((v[i].y>y)==(v[j].y>y)) continue;
        double cut=v[i].x+((double)y-v[i].y)*((double)v[j].x-v[i].x)/((double)v[j].y-v[i].y);
        if(cut>x) winding+=v[i].y>y?1:-1;
    }
    return o->poly.fill==ALTERNATE?winding&1:winding!=0;
}

/* Uncompressed BGR and BGRX scan lines. The row stride includes DWORD padding. */
static u64 bitmap(Machine *m,Drawing *g)
{
    if(A(0)!=1) return failed(m,6);
    BITMAPINFOHEADER h;
    if(U(11) || !w_try_ptr(m,A(10),sizeof h,0)) return failed(m,87);
    memcpy(&h,R(A(10),sizeof h),sizeof h);
    if(h.biSize<sizeof h || h.biPlanes!=1 || h.biCompression!=BI_RGB ||
       (h.biBitCount!=24 && h.biBitCount!=32) || h.biWidth<=0 || h.biWidth>32768 ||
       !h.biHeight || h.biHeight< -32768 || h.biHeight>32768) return failed(m,87);
    u32 height=(u32)labs(h.biHeight),width=(u32)h.biWidth,step=h.biBitCount/8;
    u32 sx=U(5),sy=U(6),first=U(7),n=U(8),stride=(step*width+3)&~3u;
    if(first>=height || !n || n>height-first || sx>=width || U(3)>width-sx ||
       sy>=height || U(4)>height-sy) return failed(m,87);
    const u8 *src=w_try_ptr(m,A(9),(u64)n*stride,0);
    if(!src) return failed(m,87);
    for(u32 j=0;j<n;j++){
        u32 row=j+first;
        if(row<sy || row-sy>=U(4)) continue;
        u32 dy=h.biHeight<0?row-sy:U(4)-1-(row-sy);
        if(U(2)+dy>=HEIGHT) continue;
        for(u32 i=0;i<U(3);i++){
            if(U(1)+i>=WIDTH) continue;
            const u8 *p=src+(u64)stride*j+(sx+i)*step;
            if(pixel(m,g,(LONG)(U(1)+i),(LONG)(U(2)+dy),p[2]|(u32)p[1]<<8|(u32)p[0]<<16,1)==CLR_INVALID)
                return failed(m,8);
        }
    }
    return n;
}
u64 w_drawing(Machine *m,const char *name)
{
    if(IS("ExtEscape")) return 0; /* No printer or driver extensions. */
    if(IS("CreatePatternBrush")) return failed(m,50);
    Drawing *g=extension(m,X_DRAW,sizeof *g);
    if(!g) return failed(m,8);
    if(!g->initialized){g->initialized=1;g->background=0xffffff;}
    u64 a=A(0),b=A(1),c=A(2),d=A(3);
    if(IS("SetDIBitsToDevice")) return bitmap(m,g);
    if(IS("CreatePolygonRgn")){
        if(U(1)<3 || U(1)>4096 || (U(2)!=ALTERNATE && U(2)!=WINDING) ||
           !w_try_ptr(m,a,8ull*U(1),0)) return failed(m,87);
        Object *region=create(g,POLY);
        if(!region) return failed(m,8);
        region->poly.points=w_copy(m,R(a,8ull*U(1)),8ull*U(1));
        if(!region->poly.points){memset(region,0,sizeof *region);return failed(m,8);}
        region->poly.count=U(1);region->poly.fill=U(2);return region->handle;
    }
    if(IS("CreatePen") || IS("CreateFontW") || IS("CreateRoundRectRgn") || IS("AddFontMemResourceEx")){
        u32 kind=IS("CreatePen")?PEN:IS("CreateFontW")?FONT:IS("CreateRoundRectRgn")?REGION:MEMORY_FONT;
        if(kind==MEMORY_FONT && (!a || !U(1) || !d)) return failed(m,87);
        Object *o=create(g,kind);
        if(!o) return failed(m,8);
        if(kind==PEN){
            o->pen.lopnStyle=U(0);o->pen.lopnWidth.x=(LONG)b;o->pen.lopnColor=U(2);
        }else if(kind==FONT){
            LOGFONTW *f=&o->font;
            f->lfHeight=(LONG)a;f->lfWidth=(LONG)b;f->lfEscapement=(LONG)c;f->lfOrientation=(LONG)d;
            f->lfWeight=(LONG)A(4);f->lfItalic=(BYTE)A(5);f->lfUnderline=(BYTE)A(6);
            f->lfStrikeOut=(BYTE)A(7);f->lfCharSet=(BYTE)A(8);f->lfOutPrecision=(BYTE)A(9);
            f->lfClipPrecision=(BYTE)A(10);f->lfQuality=(BYTE)A(11);f->lfPitchAndFamily=(BYTE)A(12);
            if(A(13)) wcsncpy(f->lfFaceName,w_wide(m,A(13)),31);
        }else if(kind==REGION){
            RECT r={(LONG)a,(LONG)b,(LONG)c,(LONG)d};
            o->region.r=r;o->region.x=(LONG)A(4);o->region.y=(LONG)A(5);
        }else PUT(d,4,1);
        return o->handle;
    }
    Object *o=lookup(g,a);
    if(IS("GetObjectW") || IS("GetObjectA")) return object(m,o,IS("GetObjectW"));
    if(IS("RemoveFontMemResourceEx") || IS("DeleteObject")){
        if(!o || (o->kind==MEMORY_FONT)!=IS("RemoveFontMemResourceEx") ||
           a==g->font || a==g->pen) return failed(m,6);
        if(o->kind==POLY) w_free(m,o->poly.points);
        memset(o,0,sizeof *o);return 1;
    }
    if(IS("PtInRegion") && o && o->kind==POLY) return contains(m,o,(LONG)b,(LONG)c);
    if(IS("PtInRegion")) return o && o->kind==REGION &&
        inside(&o->region.r,o->region.x,o->region.y,(LONG)b,(LONG)c);
    if(!a) return failed(m,6);
    if(IS("SelectObject")){
        o=lookup(g,b);
        if(!o && b!=1 && b!=2) return failed(m,6);
        if(o && o->kind!=FONT && o->kind!=PEN) return failed(m,87);
        int font=o?o->kind==FONT:b==2;
        u64 *slot=font?&g->font:&g->pen,old=*slot;
        *slot=o?b:0;return old?old:font?2:1;
    }
    if(IS("SetTextAlign")){u32 old=g->alignment;g->alignment=U(1);return old;}
    if(IS("SetBkColor")){u32 old=g->background;g->background=U(1);return old;}
    if(IS("GetPixel") || IS("SetPixel")) return pixel(m,g,(LONG)b,(LONG)c,U(3),IS("SetPixel"));
    if(IS("MoveToEx") || IS("LineTo")){
        POINT end={(LONG)b,(LONG)c};
        if(IS("MoveToEx")){if(d) memcpy(M(d,8),&g->position,8);}
        else if(!line(m,g,g->position,end)) return 0;
        g->position=end;return 1;
    }
    if(IS("Polygon")){
        if(!b || U(2)<2 || U(2)>4096) return 0;
        const POINT *v=(const POINT *)R(b,8*U(2));
        for(u32 i=0;i<U(2);i++) if(!line(m,g,v[i],v[(i+1)%U(2)])) return 0;
        return 1;
    }
    if(IS("RoundRect")){
        RECT r={(LONG)b,(LONG)c,(LONG)d,(LONG)A(4)};
        LONG x=(LONG)A(5),y=(LONG)A(6);
        Object *pen=lookup(g,g->pen);
        for(LONG j=max(0,r.top);j<min(HEIGHT,r.bottom);j++)
            for(LONG i=max(0,r.left);i<min(WIDTH,r.right);i++)
                if(inside(&r,x,y,i,j) && (!inside(&r,x,y,i-1,j) || !inside(&r,x,y,i+1,j) ||
                    !inside(&r,x,y,i,j-1) || !inside(&r,x,y,i,j+1)))
                    pixel(m,g,i,j,pen?pen->pen.lopnColor:0,1);
        return 1;
    }
    return text(m,g,name);
}
