#include "dc.h"

typedef struct { u32 type,style,width,color; Region region; } Object;
static Object pool[256];
static DC saved[128];

void g_state(Snapshot *s) { SAVE(pool); SAVE(saved); g_meta_state(s); }

void g_discard(DC *dc)
{
    for (u32 i=0;i<128;++i) if (saved[i].id==dc->id) saved[i].id=0;
}

static Object *object(u32 id)
{
    u32 i=id-0x65000000;
    return i<256 && pool[i].type ? pool+i : NULL;
}

static u32 create(Object obj)
{
    for (u32 i=0;i<256;++i) if (!pool[i].type) {
        pool[i]=obj; return 0x65000000+i;
    }
    return w_error(8);
}

HRGN g_region(const Region *r)
{
    HRGN h=CreateRectRgn(0,0,0,0);
    for (u32 i=0;i<r->count;++i) {
        HRGN part=CreateRectRgnIndirect(r->rects+i);
        CombineRgn(h,h,part,RGN_OR); DeleteObject(part);
    }
    return h;
}

HRGN g_guest_region(u32 id)
{
    Object *o=object(id);
    return o && o->type==OBJ_REGION ? g_region(&o->region) : NULL;
}

static u32 store(Region *r,HRGN h)
{
    struct { RGNDATAHEADER head; RECT rects[32]; } data;
    if (!GetRegionData(h,sizeof data,(RGNDATA *)&data) || data.head.nCount>32) return 0;
    r->count=data.head.nCount;
    memcpy(r->rects,data.rects,r->count*sizeof(RECT));
    return !r->count ? NULLREGION : r->count==1 ? SIMPLEREGION : COMPLEXREGION;
}

HGDIOBJ g_object(u32 id)
{
    if (id>=0x10000 && id<0x10015) return GetStockObject((int)(id&255));
    if (id && id<32) return CreateSolidBrush(GetSysColor((int)id-1));
    Object *o=object(id);
    if (!o) return NULL;
    if (o->type==OBJ_PEN) return CreatePen((int)o->style,(int)o->width,o->color);
    if (o->type==OBJ_BRUSH) {
        if (o->style==BS_HATCHED) return CreateHatchBrush((int)o->width,o->color);
        if (o->style==BS_DIBPATTERNPT)
            return CreateDIBPatternBrushPt(w_ptr(o->width,o->color,0),DIB_RGB_COLORS);
        if (o->style==BS_PATTERN) {
            Bitmap *b=g_bitmap(o->width);
            if (!b || b->bytes!=4) return NULL;
            HBITMAP bmp=CreateBitmap((int)b->width,(int)b->height,1,32,w_ptr(b->bits,b->height*b->pitch,0));
            HBRUSH brush=CreatePatternBrush(bmp); DeleteObject(bmp); return brush;
        }
        return CreateSolidBrush(o->color);
    }
    return NULL;
}

static u32 region(WApi api,const u32 *a,DC *dc)
{
    Object *obj=object(a[1]);
    if (api==A_CombineRgn) {
        Object *dst=object(a[0]),*src=object(a[2]);
        if (!dst || !obj || (!src && a[3]!=RGN_COPY)) return 0;
        HRGN h=g_region(&obj->region),q=src ? g_region(&src->region) : NULL;
        u32 result=CombineRgn(h,h,q,(int)a[3]) ? store(&dst->region,h) : 0;
        DeleteObject(h); if (q) DeleteObject(q); return result;
    }
    if (!dc) return 0;
    if (api==A_GetClipRgn) {
        if (!obj || obj->type!=OBJ_REGION) return UINT32_MAX;
        if (!dc->clipped) return 0;
        obj->region=dc->clip; return 1;
    }
    Bitmap *b=dc->bitmap ? g_bitmap(dc->bitmap) : NULL;
    HRGN h=dc->clipped ? g_region(&dc->clip) :
        CreateRectRgn(0,0,(int)(b ? b->width : w_width),(int)(b ? b->height : w_height));
    u32 result=0;
    if (api==A_GetClipBox) result=(u32)GetRgnBox(h,(RECT *)w_ptr(a[1],16,1));
    else if (api==A_PtVisible) result=(u32)PtInRegion(h,(int)a[1],(int)a[2]);
    else if (api==A_RectVisible) result=(u32)RectInRegion(h,(RECT *)w_ptr(a[1],16,0));
    else {
        int ok=0;
        if (api==A_OffsetClipRgn) ok=OffsetRgn(h,(int)a[1],(int)a[2]);
        else if (api==A_ExcludeClipRect || api==A_IntersectClipRect) {
            HRGN cut=CreateRectRgn((int)a[1],(int)a[2],(int)a[3],(int)a[4]);
            ok=CombineRgn(h,h,cut,api==A_ExcludeClipRect ? RGN_DIFF : RGN_AND); DeleteObject(cut);
        } else if (!a[1]) { dc->clipped=0; result=SIMPLEREGION; }
        else if (obj && obj->type==OBJ_REGION) {
            HRGN part=g_region(&obj->region);
            int mode=api==A_ExtSelectClipRgn ? (int)a[2] : RGN_COPY;
            ok=mode==RGN_COPY ? CombineRgn(h,part,NULL,mode) : CombineRgn(h,h,part,mode);
            DeleteObject(part);
        }
        if (ok && (result=store(&dc->clip,h))!=0) dc->clipped=1;
    }
    DeleteObject(h); return result;
}

static u32 entries(WApi api,const u32 *a,DC *dc)
{
    Palette *p=g_palette(dc ? dc->palette : a[0]);
    const u8 *bytes=p ? p->entries : NULL;
    u32 count=p ? p->count : 256;
    if (!p && dc && dc->bitmap) {
        Bitmap *b=g_bitmap(dc->bitmap);
        if (b && b->bytes==1) bytes=b->colors;
    }
    if (api==A_GetNearestPaletteIndex) {
        u32 best=UINT32_MAX,index=0;
        if (!bytes) return UINT32_MAX;
        for (u32 i=0;i<count;++i) {
            u32 d=0;
            for (u32 k=0;k<3;++k) {
                int t=(int)bytes[4*i+k]-(int)((a[1]>>(8*k))&255);
                d+=(u32)(t*t);
            }
            if (d<best) { best=d; index=i; }
        }
        return index;
    }
    if (!a[3]) return count;
    if (a[1]>=count) return 0;
    u32 n=a[2]<count-a[1] ? a[2] : count-a[1];
    if (!n) return 0;
    if (bytes) memcpy(w_ptr(a[3],n*4,1),bytes+4*a[1],n*4);
    else for (u32 i=0;i<n;++i) wr32(a[3]+4*i,(i+a[1])*0x10101);
    return n;
}

static u32 transform(WApi api,const u32 *a,DC *dc)
{
    LONG *v;
    switch (api) {
    case A_GetWindowOrgEx: case A_SetWindowOrgEx: case A_OffsetWindowOrgEx: v=&dc->wo.x; break;
    case A_GetViewportOrgEx: case A_SetViewportOrgEx: case A_OffsetViewportOrgEx: v=&dc->vo.x; break;
    case A_GetWindowExtEx: case A_SetWindowExtEx: case A_ScaleWindowExtEx: v=&dc->we.cx; break;
    case A_GetViewportExtEx: case A_SetViewportExtEx: case A_ScaleViewportExtEx: v=&dc->ve.cx; break;
    case A_SetBrushOrgEx: v=&dc->org.x; break;
    default: v=&dc->point.x; break;
    }
    switch (api) {
    case A_GetViewportExtEx: case A_GetViewportOrgEx: case A_GetWindowExtEx: case A_GetWindowOrgEx:
    case A_GetCurrentPositionEx: memcpy(w_ptr(a[1],8,1),v,8); return 1;
    case A_ScaleViewportExtEx: case A_ScaleWindowExtEx:
        if (!a[2] || !a[4]) return 0;
        if (a[5]) memcpy(w_ptr(a[5],8,1),v,8);
        v[0]=MulDiv(v[0],(int)a[1],(int)a[2]); v[1]=MulDiv(v[1],(int)a[3],(int)a[4]); return 1;
    default:
        if (a[3]) memcpy(w_ptr(a[3],8,1),v,8);
        if (api==A_OffsetWindowOrgEx || api==A_OffsetViewportOrgEx) {
            v[0]=(LONG)((u32)v[0]+a[1]); v[1]=(LONG)((u32)v[1]+a[2]);
        } else memcpy(v,a+1,8);
        return 1;
    }
}

u32 g_extra(WApi api,const u32 *a,DC *dc)
{
    u32 p=a[0],q=a[1],r=a[2];
    Object *o=object(p);
    switch (api) {
    case A_CreateBitmap: {
        if (!p || p>4096 || !q || q>4096 || r!=1 || (a[3]!=32 && a[3]!=1)) return 0;
        u32 args[]={0,p,q},id=w_gdi(A_CreateCompatibleBitmap,args);
        Bitmap *b=id ? g_bitmap(id) : NULL;
        if (b && a[4]) {
            if (a[3]==32) memcpy(w_ptr(b->bits,p*q*4,1),w_ptr(a[4],p*q*4,0),p*q*4);
            else for (u32 y=0;y<q;++y) for (u32 x=0;x<p;++x)
                wr32(b->bits+(y*p+x)*4,rd8(a[4]+y*((p+15)/16)*2+x/8)&(128u>>(x%8)) ? 0xffffff : 0);
        }
        return id;
    }
    case A_CreatePen: return create((Object){OBJ_PEN,p,q,r,{0}});
    case A_ExtCreatePen: return create((Object){OBJ_PEN,p&15,q,rd32(r+4),{0}});
    case A_CreateSolidBrush: return create((Object){OBJ_BRUSH,0,0,p,{0}});
    case A_CreateHatchBrush: return create((Object){OBJ_BRUSH,BS_HATCHED,p,q,{0}});
    case A_CreateDIBPatternBrushPt: {
        if (!p || q || rd32(p)!=40 || rd16(p+12)!=1 || rd32(p+16)) return w_error(87);
        u32 bits=rd16(p+14),width=rd32(p+4),height=rd32(p+8),n=rd32(p+32);
        if (!width || width>4096 || !height || height>4096 || n>256 ||
            (bits!=1 && bits!=4 && bits!=8 && bits!=24 && bits!=32)) return w_error(87);
        if (!n && bits<=8) n=1u<<bits;
        u32 size=40+4*n+((bits*width+31)/32)*4*height;
        u32 alloc[]={0,size},addr=w_heap(A_GlobalAlloc,alloc);
        if (!addr) return 0;
        memcpy(w_ptr(addr,size,1),w_ptr(p,size,0),size);
        u32 id=create((Object){OBJ_BRUSH,BS_DIBPATTERNPT,addr,size,{0}});
        if (!id) w_heap(A_GlobalFree,&addr);
        return id;
    }
    case A_CreatePatternBrush: return p && g_bitmap(p) ? create((Object){OBJ_BRUSH,BS_PATTERN,p,0,{0}}) : 0;
    case A_CreateEllipticRgn: case A_CreateEllipticRgnIndirect: case A_CreateRoundRectRgn:
    case A_CreatePolygonRgn: case A_CreatePolyPolygonRgn: {
        HRGN h;
        if (api==A_CreatePolygonRgn || api==A_CreatePolyPolygonRgn) {
            u32 total=q;
            if (api==A_CreatePolyPolygonRgn) {
                if (!r || r>4096) return 0;
                total=0;
                for (u32 i=0;i<r;++i) {
                    u32 n=rd32(q+4*i);
                    if (n>65536-total) return 0;
                    total+=n;
                }
            }
            if (!total || total>65536) return 0;
            POINT *points=(POINT *)w_ptr(p,8*total,0);
            h=api==A_CreatePolygonRgn ? CreatePolygonRgn(points,(int)q,(int)r) :
                CreatePolyPolygonRgn(points,(int *)w_ptr(q,4*r,0),(int)r,(int)a[3]);
        } else if (api==A_CreateEllipticRgnIndirect) h=CreateEllipticRgnIndirect((RECT *)w_ptr(p,16,0));
        else if (api==A_CreateEllipticRgn) h=CreateEllipticRgn((int)p,(int)q,(int)r,(int)a[3]);
        else h=CreateRoundRectRgn((int)p,(int)q,(int)r,(int)a[3],(int)a[4],(int)a[5]);
        Object obj={.type=OBJ_REGION};
        u32 ok=h && store(&obj.region,h);
        if (h) DeleteObject(h);
        return ok ? create(obj) : 0;
    }
    case A_OffsetRgn: case A_GetRgnBox: case A_RectInRegion: case A_PtInRegion:
    case A_GetRegionData: case A_EqualRgn: {
        if (!o || o->type!=OBJ_REGION) return 0;
        HRGN h=g_region(&o->region);
        u32 result=0;
        if (api==A_OffsetRgn && OffsetRgn(h,(int)q,(int)r)) result=store(&o->region,h);
        if (api==A_GetRgnBox) result=(u32)GetRgnBox(h,(RECT *)w_ptr(q,16,1));
        if (api==A_RectInRegion) result=(u32)RectInRegion(h,(RECT *)w_ptr(q,16,0));
        if (api==A_PtInRegion) result=(u32)PtInRegion(h,(int)q,(int)r);
        if (api==A_GetRegionData) result=GetRegionData(h,q,r && q ? (RGNDATA *)w_ptr(r,q,1) : NULL);
        if (api==A_EqualRgn && object(q) && object(q)->type==OBJ_REGION) {
            HRGN other=g_region(&object(q)->region);
            result=(u32)EqualRgn(h,other); DeleteObject(other);
        }
        DeleteObject(h); return result;
    }
    case A_CreateRectRgn: case A_CreateRectRgnIndirect: case A_SetRectRgn: {
        Object obj={.type=OBJ_REGION};
        if (api==A_CreateRectRgnIndirect) memcpy(obj.region.rects,w_ptr(p,16,0),16);
        else memcpy(obj.region.rects,a+(api==A_SetRectRgn),16);
        obj.region.count=!IsRectEmpty(obj.region.rects);
        if (api!=A_SetRectRgn) return create(obj);
        if (!o || o->type!=OBJ_REGION) return 0;
        *o=obj; return 1;
    }
    case A_CombineRgn: case A_GetClipRgn: case A_GetClipBox: case A_PtVisible: case A_RectVisible:
    case A_IntersectClipRect: case A_ExcludeClipRect: case A_SelectClipRgn: case A_ExtSelectClipRgn:
    case A_OffsetClipRgn: return region(api,a,dc);
    case A_GetNearestPaletteIndex: case A_GetPaletteEntries: return entries(api,a,NULL);
    case A_GetSystemPaletteEntries: return entries(api,a,dc);
    case A_GetObjectType:
        if (!p) return 0;
        if (dc) return dc->bitmap ? OBJ_MEMDC : OBJ_DC;
        if (o) return o->type;
        if (g_font_id(p)) return OBJ_FONT;
        if (g_bitmap(p)) return OBJ_BITMAP;
        return g_palette(p) ? OBJ_PAL : 0;
    case A_UnrealizeObject: return o || (p && g_palette(p));
    case A_DeleteObject:
        if (!o) return 0;
        if (o->type==OBJ_BRUSH && o->style==BS_DIBPATTERNPT) w_heap(A_GlobalFree,&o->width);
        o->type=0; return 1;
    default: break;
    }
    if (!dc) return w_error(6);
    u32 *field=NULL;
    switch (api) {
    case A_SaveDC:
        for (u32 i=0;i<128;++i) if (!saved[i].id) { saved[i]=*dc; return ++dc->depth; }
        return 0;
    case A_RestoreDC: {
        u32 depth=(s32)q<0 ? dc->depth+q : q-1;
        if (depth>=dc->depth) return 0;
        for (u32 i=0;i<128;++i) if (saved[i].id==p && saved[i].depth>=depth) {
            if (saved[i].depth==depth) *dc=saved[i];
            saved[i].id=0;
        }
        return 1;
    }
    case A_SelectObject: {
        Object *obj=object(q);
        u32 type=obj ? obj->type : q<=0x10005 ? OBJ_BRUSH : q<=0x10008 ? OBJ_PEN : OBJ_FONT;
        if (type==OBJ_REGION) return region(A_SelectClipRgn,a,dc);
        field=type==OBJ_BRUSH ? &dc->brush : type==OBJ_PEN ? &dc->pen : &dc->font; break;
    }
    case A_GetBkColor: return dc->bg;
    case A_GetBkMode: return dc->bkmode;
    case A_GetMapMode: return dc->map;
    case A_GetNearestColor: return q;
    case A_GetPolyFillMode: return dc->fill;
    case A_GetROP2: return dc->rop;
    case A_GetStretchBltMode: return dc->stretch;
    case A_GetTextAlign: return dc->align;
    case A_GetTextColor: return dc->color;
    case A_GetSystemPaletteUse: return dc->use;
    case A_SetBkMode: field=&dc->bkmode; break;
    case A_SetArcDirection: field=&dc->arc; break;
    case A_SetPolyFillMode: field=&dc->fill; break;
    case A_SetROP2: field=&dc->rop; break;
    case A_SetTextJustification: dc->justify=q; dc->breaks=r; return 1;
    case A_SetMapperFlags: field=&dc->mapper; break;
    case A_SetTextCharacterExtra: field=&dc->extra; break;
    case A_GetWindowOrgEx: case A_GetViewportOrgEx: case A_GetWindowExtEx: case A_GetViewportExtEx:
    case A_SetWindowOrgEx: case A_SetViewportOrgEx: case A_SetWindowExtEx: case A_SetViewportExtEx:
    case A_OffsetWindowOrgEx: case A_OffsetViewportOrgEx: case A_ScaleWindowExtEx: case A_ScaleViewportExtEx:
    case A_GetCurrentPositionEx: case A_SetBrushOrgEx: case A_MoveToEx: return transform(api,a,dc);
    default: return g_render(api,a,dc);
    }
    u32 old=*field; *field=q; return old;
}
