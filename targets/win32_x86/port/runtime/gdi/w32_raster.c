/* Recreate host drawing objects for each operation. Only guest pixels,
 * coordinates and object descriptions enter a rewind snapshot. */
#include "dc.h"
#include "w32_files.h"
#include "w32_loader.h"
#include "w32_windows.h"

static char private_font[MAX_PATH];
static int attempted;

void g_close(void)
{
    g_font_clear();
    if (*private_font) RemoveFontResourceExA(private_font,FR_PRIVATE,NULL);
    private_font[0]=0; attempted=0;
}

void g_font_media(void)
{
    if (attempted) return;
    attempted=1;
    WPath path;
    if (w_path(&path,GUEST_ROOT "FONTS\\UNCIAL.TTF",0) && AddFontResourceExA(path.media,FR_PRIVATE,NULL))
        strcpy_s(private_font,sizeof private_font,path.media);
}

typedef struct { BITMAPINFOHEADER header; RGBQUAD colors[256]; } Info;
typedef struct { HDC h; HBITMAP image; u8 *bits,*guest; u32 size,width,height; } Target;

static int attach(Target *t,DC *dc,int write)
{
    Bitmap *b=dc->bitmap ? g_bitmap(dc->bitmap) : NULL;
    u32 width=b ? b->width : w_width,height=b ? b->height : w_height;
    if (!width || !height || width>4096 || height>4096) return 0;
    Info info={0};
    info.header.biSize=40; info.header.biWidth=(LONG)width;
    info.header.biHeight=b && !b->down ? (LONG)height : -(LONG)height;
    info.header.biPlanes=1; info.header.biBitCount=b ? (WORD)(8*b->bytes) : 32;
    if (b && b->bytes==1) {
        Palette *p=g_palette(dc->palette);
        for (u32 i=0;i<256;++i) {
            const u8 *c=(p && i<p->count ? p->entries : b->colors)+4*i;
            info.colors[i]=(RGBQUAD){c[2],c[1],c[0],0};
        }
    }
    t->width=width; t->height=height; t->size=height*(b ? b->pitch : width*4);
    t->image=CreateDIBSection(t->h,(BITMAPINFO *)&info,DIB_RGB_COLORS,(void **)&t->bits,NULL,0);
    if (!t->image) return 0;
    SelectObject(t->h,t->image);
    if (b) {
        t->guest=w_ptr(b->bits,t->size,write);
        memcpy(t->bits,t->guest,t->size);
    } else if (w_display.width==width && w_display.height==height)
        memcpy(t->bits,w_display.pixels,t->size);
    return 1;
}

static u32 dib(HDC h,const u32 *a)
{
    u32 p=a[10],width=rd32(p+4),height=rd32(p+8),bits=rd16(p+14);
    if ((s32)height<0) height=0-height;
    if (!width || !height || width>4096 || height>4096 || rd32(p)!=40 || rd16(p+12)!=1 ||
        (bits!=8 && bits!=16 && bits!=24 && bits!=32) || rd32(p+16) || a[11]>1) return UINT32_MAX;
    u32 n=rd32(p+32);
    if (!n && bits==8) n=256;
    if (n>256) return UINT32_MAX;
    const BITMAPINFO *info=(const BITMAPINFO *)w_ptr(p,40+n*(a[11] ? 2 : 4),0);
    /* A temporary host DC has a stock palette, not the guest's logical
     * palette. Resolve the WORD indices before creating the host DIB. */
    Info rgb={0};
    DC *dc=g_context(a[0]);
    Palette *pal=dc ? g_palette(dc->palette) : NULL;
    u32 usage=a[11];
    if (usage==DIB_PAL_COLORS && pal && bits==8) {
        memcpy(&rgb.header,info,40);
        for (u32 i=0;i<n;++i) {
            u32 index=rd16(p+40+2*i);
            if (index>=pal->count) return UINT32_MAX;
            const u8 *e=pal->entries+4*index;
            rgb.colors[i]=(RGBQUAD){e[2],e[1],e[0],0};
        }
        info=(const BITMAPINFO *)&rgb;
        usage=DIB_RGB_COLORS;
    }
    u32 pitch=((width*bits+31)/32)*4;
    const u8 *pixels=w_ptr(a[9],height*pitch,0);
    HDC src=CreateCompatibleDC(h);
    if (!src) return UINT32_MAX;
    void *storage=NULL;
    HBITMAP image=CreateDIBSection(h,info,usage,&storage,NULL,0);
    if (!image) { DeleteDC(src); return UINT32_MAX; }
    memcpy(storage,pixels,height*pitch);
    SelectObject(src,image);
    int y=(int)((s32)rd32(p+8)<0 ? a[6] : height-a[6]-a[8]);
    int ok=StretchBlt(h,(int)a[1],(int)a[2],(int)a[3],(int)a[4],src,
                      (int)a[5],y,(int)a[7],(int)a[8],a[12]);
    DeleteDC(src); DeleteObject(image);
    return ok ? a[8] : UINT32_MAX;
}

static u32 draw(HDC h,WApi api,const u32 *a)
{
    int x=(int)a[1],y=(int)a[2],w=(int)a[3],height=(int)a[4];
    switch (api) {
    case A_StretchDIBits: return dib(h,a);
    case A_BitBlt: {
        DC *src=g_context(a[5]);
        if (!src) return 0;
        Target from={.h=CreateCompatibleDC(NULL)};
        int ok=from.h && attach(&from,src,0) && BitBlt(h,x,y,w,height,from.h,(int)a[6],(int)a[7],a[8]);
        DeleteDC(from.h); if (from.image) DeleteObject(from.image); return (u32)ok;
    }
    case A_PatBlt: return (u32)PatBlt(h,x,y,w,height,a[5]);
    case A_Ellipse: return (u32)Ellipse(h,x,y,w,height);
    case A_RoundRect: return (u32)RoundRect(h,x,y,w,height,(int)a[5],(int)a[6]);
    case A_Arc: return (u32)Arc(h,x,y,w,height,(int)a[5],(int)a[6],(int)a[7],(int)a[8]);
    case A_Pie: return (u32)Pie(h,x,y,w,height,(int)a[5],(int)a[6],(int)a[7],(int)a[8]);
    case A_Chord: return (u32)Chord(h,x,y,w,height,(int)a[5],(int)a[6],(int)a[7],(int)a[8]);
    case A_FloodFill: return (u32)FloodFill(h,x,y,a[3]);
    case A_ExtFloodFill: return (u32)ExtFloodFill(h,x,y,a[3],a[4]);
    case A_PaintRgn: case A_InvertRgn: case A_FillRgn: case A_FrameRgn: {
        HRGN region=g_guest_region(a[1]);
        if (!region) return 0;
        HBRUSH brush=api==A_FillRgn || api==A_FrameRgn ? g_object(a[2]) : NULL;
        BOOL ok=api==A_PaintRgn ? PaintRgn(h,region) : api==A_InvertRgn ? InvertRgn(h,region) :
            !brush ? 0 : api==A_FillRgn ? FillRgn(h,region,brush) : FrameRgn(h,region,brush,w,height);
        if (brush) DeleteObject(brush);
        DeleteObject(region); return (u32)ok;
    }
    case A_AngleArc: {
        float start,sweep;
        memcpy(&start,a+4,4); memcpy(&sweep,a+5,4);
        return (u32)AngleArc(h,x,y,a[3],start,sweep);
    }
    case A_PolyPolygon: case A_PolyPolyline: {
        if (!a[3] || a[3]>4096) return 0;
        u32 n=0;
        for (u32 i=0;i<a[3];++i) {
            u32 count=rd32(a[2]+4*i);
            if (!count || count>65536-n) return 0;
            n+=count;
        }
        POINT *pts=(POINT *)w_ptr(a[1],8*n,0);
        const void *counts=w_ptr(a[2],4*a[3],0);
        return (u32)(api==A_PolyPolygon ? PolyPolygon(h,pts,counts,w) : PolyPolyline(h,pts,counts,a[3]));
    }
    case A_Polygon: case A_Polyline: case A_PolyBezier: {
        if (!a[2] || a[2]>65536) return 0;
        POINT *pts=(POINT *)w_ptr(a[1],a[2]*8,0);
        if (api==A_PolyBezier) return (u32)PolyBezier(h,pts,a[2]);
        return (u32)(api==A_Polygon ? Polygon(h,pts,y) : Polyline(h,pts,y));
    }
    case A_Rectangle: return (u32)Rectangle(h,x,y,w,height);
    case A_LineTo: return (u32)LineTo(h,x,y);
    case A_ArcTo: return (u32)ArcTo(h,x,y,w,height,(int)a[5],(int)a[6],(int)a[7],(int)a[8]);
    case A_PolyDraw: case A_PolyBezierTo: case A_PolylineTo: {
        if (!a[2] || a[2]>65536) return 0;
        POINT *pts=(POINT *)w_ptr(a[1],8*a[2],0);
        if (api==A_PolyDraw) return (u32)PolyDraw(h,pts,w_ptr(a[3],a[2],0),y);
        return (u32)(api==A_PolyBezierTo ? PolyBezierTo(h,pts,a[2]) : PolylineTo(h,pts,a[2]));
    }
    case A_DrawEdge: return (u32)DrawEdge(h,(RECT *)w_ptr(a[1],16,1),a[2],a[3]);
    case A_DrawFocusRect: return (u32)DrawFocusRect(h,(RECT *)w_ptr(a[1],16,0));
    case A_InvertRect: return (u32)InvertRect(h,(RECT *)w_ptr(a[1],16,0));
    case A_FrameRect: case A_FillRect: {
        HBRUSH brush=g_object(a[2]);
        RECT *rect=(RECT *)w_ptr(a[1],16,0);
        int ok=api==A_FillRect ? FillRect(h,rect,brush) : FrameRect(h,rect,brush);
        if (brush) DeleteObject(brush);
        return (u32)ok;
    }
    case A_TextOutA:
        return !a[4] || (a[4]<=65536 && TextOutA(h,x,y,(char *)w_ptr(a[3],a[4],0),height));
    case A_ExtTextOutA:
        if (a[6]>65536) return 0;
        return (u32)ExtTextOutA(h,x,y,a[3],a[4] ? (RECT *)w_ptr(a[4],16,0) : NULL,
            a[6] ? (char *)w_ptr(a[5],a[6]*(a[3]&ETO_GLYPH_INDEX ? 2 : 1),0) : "",
            a[6],a[7] && a[6] ? (int *)w_ptr(a[7],a[6]*(a[3]&ETO_PDY ? 8 : 4),0) : NULL);
    case A_DrawTextW: case A_DrawTextExA: case A_DrawTextExW: {
        int wide=api!=A_DrawTextExA;
        u32 n=a[2];
        if (n==UINT32_MAX) n=wide ? (u32)wcslen(w_utf16(a[1])) : (u32)strlen(w_str(a[1]));
        if (!n || n>65536 || (a[4]&DT_MODIFYSTRING)) return 0;
        void *text=w_ptr(a[1],wide ? 2*n : n,0);
        RECT *box=(RECT *)w_ptr(a[3],16,1);
        DRAWTEXTPARAMS *params=NULL;
        if (api!=A_DrawTextW && a[5]) {
            if (rd32(a[5])!=sizeof *params) return w_error(87);
            params=(DRAWTEXTPARAMS *)w_ptr(a[5],sizeof *params,1);
        }
        return (u32)(wide ? DrawTextExW(h,text,(int)n,box,a[4],params) :
                            DrawTextExA(h,text,(int)n,box,a[4],params));
    }
    case A_DrawTextA: {
        u32 n=y<0 ? (u32)strlen(w_str(a[1])) : a[2];
        if (!n || n>65536 || (a[4]&DT_MODIFYSTRING)) return 0;
        return (u32)DrawTextA(h,(char *)w_ptr(a[1],n,0),(int)n,(RECT *)w_ptr(a[3],16,1),a[4]);
    }
    case A_TabbedTextOutA: case A_GetTabbedTextExtentA: {
        int measure=api==A_GetTabbedTextExtentA;
        const u32 *v=a+(measure ? 1 : 3);
        if (v[1]>65536 || v[2]>256) return 0;
        const char *text=(char *)w_ptr(v[0],v[1],0);
        const int *tabs=v[2] ? (int *)w_ptr(v[3],4*v[2],0) : NULL;
        return measure ? GetTabbedTextExtentA(h,text,(int)v[1],(int)v[2],tabs) :
            (u32)TabbedTextOutA(h,x,y,text,(int)v[1],(int)v[2],tabs,(int)v[4]);
    }
    default: return w_error(120);
    }
}

u32 w_client_origin(u32 hwnd);

static void buttons(HDC h,u32 parent)
{
    int saved=SaveDC(h);
    if (!saved) return;
    SelectObject(h,GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(h,TRANSPARENT);
    for (u32 i=0;i<32;++i) {
        Window *w=w_windows+i;
        if (!w->hwnd || !w->visible || w->parent!=parent || w->atom!=0x80) continue;
        RECT r;
        memcpy(&r,w->rect,sizeof r);
        u32 flags=(w->style&WS_DISABLED) ? DFCS_INACTIVE : 0;
        SetTextColor(h,GetSysColor(flags ? COLOR_GRAYTEXT : COLOR_BTNTEXT));
        int push=(w->style&BS_PUSHLIKE) || (w->style&15)<2;
        if (w->user) flags|=push ? DFCS_PUSHED : DFCS_CHECKED;
        RECT box=r;
        if (!push) box.right=box.left+14;
        DrawFrameControl(h,&box,DFC_BUTTON,flags|(push ? DFCS_BUTTONPUSH :
                         (w->style&15)==BS_AUTORADIOBUTTON ? DFCS_BUTTONRADIO : DFCS_BUTTONCHECK));
        if (!push) r.left+=16;
        DrawTextA(h,w->title,-1,&r,DT_SINGLELINE|DT_VCENTER|(push ? DT_CENTER : DT_LEFT));
    }
    RestoreDC(h,saved);
}

static u32 operate(Target *t,DC *dc,WApi api,const u32 *a)
{
    HDC h=t->h;
    switch (api) {
    case A_DPtoLP: case A_LPtoDP: {
        if (a[2]>65536) return 0;
        POINT *pts=(POINT *)w_ptr(a[1],a[2]*8,1);
        return (u32)(api==A_DPtoLP ? DPtoLP(h,pts,(int)a[2]) : LPtoDP(h,pts,(int)a[2]));
    }
    case A_GetTextFaceA: return (u32)GetTextFaceA(h,(int)a[1],a[2] ? (char *)w_ptr(a[2],a[1],1) : NULL);
    case A_GetTextExtentPointA:
        if (a[2]>65536) return 0;
        return (u32)GetTextExtentPointA(h,a[2] ? (char *)w_ptr(a[1],a[2],0) : "",(int)a[2],(SIZE *)w_ptr(a[3],8,1));
    case A_GetCharABCWidthsA: case A_GetCharABCWidthsFloatA: case A_GetCharWidthFloatA: {
        if (a[1]>a[2] || a[2]>255) return 0;
        u32 n=a[2]-a[1]+1;
        if (api==A_GetCharWidthFloatA)
            return (u32)GetCharWidthFloatA(h,a[1],a[2],(float *)w_ptr(a[3],4*n,1));
        void *dst=w_ptr(a[3],12*n,1);
        return (u32)(api==A_GetCharABCWidthsA ? GetCharABCWidthsA(h,a[1],a[2],dst) :
            GetCharABCWidthsFloatA(h,a[1],a[2],dst));
    }
    case A_GetKerningPairsA:
        if (a[1]>65536) return 0;
        return GetKerningPairsA(h,a[1],a[2] && a[1] ? (KERNINGPAIR *)w_ptr(a[2],8*a[1],1) : NULL);
    case A_SetMiterLimit: {
        FLOAT limit;
        memcpy(&limit,a+1,4);
        if (!SetMiterLimit(h,limit,a[2] ? (FLOAT *)w_ptr(a[2],4,1) : NULL)) return 0;
        dc->miter=limit; return 1;
    }
    case A_GetGlyphOutlineA:
        if (!a[3] || !a[6] || a[4]>0x1000000) return UINT32_MAX;
        return GetGlyphOutlineA(h,a[1],a[2],(GLYPHMETRICS *)w_ptr(a[3],sizeof(GLYPHMETRICS),1),
            a[4],a[4] && a[5] ? w_ptr(a[5],a[4],1) : NULL,(MAT2 *)w_ptr(a[6],sizeof(MAT2),0));
    case A_GetMiterLimit: return (u32)GetMiterLimit(h,(FLOAT *)w_ptr(a[1],4,1));
    case A_GetAspectRatioFilterEx: return (u32)GetAspectRatioFilterEx(h,(SIZE *)w_ptr(a[1],8,1));
    case A_GetColorAdjustment: return (u32)GetColorAdjustment(h,(COLORADJUSTMENT *)w_ptr(a[1],sizeof(COLORADJUSTMENT),1));
    case A_GetFontData: return GetFontData(h,a[1],a[2],a[3] && a[4] ? w_ptr(a[3],a[4],1) : NULL,a[4]);
    case A_GetCharWidthA:
        if (a[1]>a[2] || a[2]>255) return 0;
        return (u32)GetCharWidth32A(h,a[1],a[2],(int *)w_ptr(a[3],4*(a[2]-a[1]+1),1));
    case A_GetTabbedTextExtentA: return draw(h,api,a);
    case A_DrawTextW: case A_DrawTextExA: case A_DrawTextExW:
    case A_DrawTextA: if (a[4]&DT_CALCRECT) return draw(h,api,a); break;
    case A_PaintRgn: case A_InvertRgn: case A_FillRgn: case A_FrameRgn:
    case A_AngleArc: case A_PolyPolygon: case A_PolyPolyline:
    case A_Ellipse: case A_RoundRect: case A_Arc: case A_Pie: case A_Chord: case A_FloodFill:
    case A_ExtFloodFill: case A_Polygon: case A_Polyline: case A_PolyBezier:
    case A_BitBlt: case A_PatBlt: case A_StretchDIBits: case A_LineTo: case A_Rectangle: case A_PolyDraw:
    case A_ArcTo: case A_PolyBezierTo: case A_PolylineTo: case A_DrawEdge: case A_DrawFocusRect: case A_InvertRect:
    case A_FillRect: case A_FrameRect: case A_TextOutA: case A_ExtTextOutA: case A_TabbedTextOutA: break;
    default: return w_error(120);
    }
    if (!attach(t,dc,1)) return 0;
    if (dc->clipped) {
        HRGN clip=g_region(&dc->clip); SelectClipRgn(h,clip); DeleteObject(clip);
    }
    u32 parent=t->guest ? 0 : dc->id-0x60000000;
    if (parent) {
        u32 origin=w_client_origin(parent);
        OffsetViewportOrgEx(h,(s16)origin,(s16)(origin>>16),NULL);
    }
    u32 result=draw(h,api,a);
    if (parent) buttons(h,parent);
    GdiFlush(); GetCurrentPositionEx(h,&dc->point);
    if (result && result!=UINT32_MAX) {
        if (t->guest) memcpy(t->guest,t->bits,t->size);
        else w_present_dib(0,t->width,t->height,t->bits,NULL);
    }
    return result;
}

typedef struct { u32 fn,param,buf; } Enum;
static int CALLBACK family(const LOGFONTA *font,const TEXTMETRICA *tm,DWORD type,LPARAM data)
{
    Enum *e=(Enum *)data;
    memcpy(w_ptr(e->buf,sizeof *font,1),font,sizeof *font);
    memcpy(w_ptr(e->buf+128,sizeof *tm,1),tm,sizeof *tm);
    u32 args[]={e->buf,e->buf+128,type,e->param};
    return (int)w_callback(e->fn,args,4,0);
}

u32 g_render(WApi api,const u32 *a,DC *dc)
{
    g_font_media();
    Target t={.h=CreateCompatibleDC(NULL)};
    HDC h=t.h;
    if (!h) return 0;
    if (api==A_EnumFontFamiliesA) {
        Enum e={a[2],a[3],w_alloc(256)};
        int result=EnumFontFamiliesA(h,a[1] ? w_str(a[1]) : NULL,family,(LPARAM)&e);
        DeleteDC(h); return (u32)result;
    }
    HGDIOBJ pen=g_object(dc->pen),brush=g_object(dc->brush);
    HFONT font=g_font_id(dc->font) ? CreateFontIndirectA(g_fonts+(dc->font-0x64000000u)) : NULL;
    if (pen) SelectObject(h,pen);
    if (brush) SelectObject(h,brush);
    if (font) SelectObject(h,font);
    SetMapMode(h,(int)dc->map);
    SetWindowOrgEx(h,dc->wo.x,dc->wo.y,NULL); SetViewportOrgEx(h,dc->vo.x,dc->vo.y,NULL);
    SetWindowExtEx(h,dc->we.cx,dc->we.cy,NULL); SetViewportExtEx(h,dc->ve.cx,dc->ve.cy,NULL);
    MoveToEx(h,dc->point.x,dc->point.y,NULL); SetBrushOrgEx(h,dc->org.x,dc->org.y,NULL);
    SetTextColor(h,dc->color); SetBkColor(h,dc->bg); SetTextAlign(h,dc->align);
    SetBkMode(h,(int)dc->bkmode); SetROP2(h,(int)dc->rop); SetPolyFillMode(h,(int)dc->fill);
    SetMiterLimit(h,dc->miter,NULL);
    SetArcDirection(h,(int)dc->arc); SetTextCharacterExtra(h,(int)dc->extra);
    SetMapperFlags(h,dc->mapper);
    SetTextJustification(h,(int)dc->justify,(int)dc->breaks);
    SetStretchBltMode(h,(int)dc->stretch);
    u32 result=operate(&t,dc,api,a);
    DeleteDC(h);
    if (t.image) DeleteObject(t.image);
    if (pen) DeleteObject(pen);
    if (brush) DeleteObject(brush);
    if (font) DeleteObject(font);
    return result;
}
