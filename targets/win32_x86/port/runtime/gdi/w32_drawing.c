#include "dc.h"
#include "w32_files.h"

/* LoadImage of a bitmap file. A section keeps the file's own depth and rows;
 * without LR_CREATEDIBSECTION the image takes the 32-bit screen format. */
u32 w_load_bitmap(u32 name,u32 width,u32 height,u32 flags)
{
    WPath path;
    if (!w_path(&path,w_str(name),0)) return w_error(2);
    const char *file=GetFileAttributesA(path.save)!=INVALID_FILE_ATTRIBUTES ? path.save : path.media;
    HBITMAP image=LoadImageA(NULL,file,IMAGE_BITMAP,(int)width,(int)height,LR_LOADFROMFILE|LR_CREATEDIBSECTION);
    if (!image) {
        if (w_trace) fprintf(stderr,"bitmap %s error=%lu\n",file,GetLastError());
        return w_error(GetLastError());
    }
    struct { BITMAPINFOHEADER head; u32 colors[256]; } info={.head={.biSize=40}};
    DIBSECTION s={0};
    WORD bits=0;
    u32 result=0,frame=w_thread->cpu.esp-1072-8,out=frame+1064;
    if (GetObjectA(image,sizeof s,&s)!=sizeof s) goto done;
    bits=flags&LR_CREATEDIBSECTION ? s.dsBm.bmBitsPixel : (WORD)32;
    if (bits!=8 && bits!=24 && bits!=32) { w_error(120); goto done; }
    info.head.biWidth=s.dsBm.bmWidth; info.head.biHeight=s.dsBm.bmHeight;
    info.head.biPlanes=1; info.head.biBitCount=bits;
    HDC dc=CreateCompatibleDC(NULL);
    HGDIOBJ old=SelectObject(dc,image);
    if (bits==8) GetDIBColorTable(dc,0,256,(RGBQUAD *)info.colors);
    SelectObject(dc,old);
    memcpy(w_ptr(frame,sizeof info,1),&info,sizeof info);
    u32 args[]={0,frame,0,out,0,0};
    result=w_gdi(A_CreateDIBSection,args);
    if (result) {
        Bitmap *b=g_bitmap(result);
        u32 size=b->pitch*b->height;
        void *pixels=malloc(size); /* the kernel cannot fill protected guest pages */
        if (pixels && GetDIBits(dc,image,0,b->height,pixels,(BITMAPINFO *)&info,DIB_RGB_COLORS))
            memcpy(w_ptr(b->bits,size,1),pixels,size);
        else { w_gdi(A_DeleteObject,&result); result=w_error(8); }
        free(pixels);
    }
    DeleteDC(dc);
done:
    DeleteObject(image);
    if (w_trace) fprintf(stderr,"bitmap %s %ldx%ld bits=%u id=%08x\n",file,s.dsBm.bmWidth,s.dsBm.bmHeight,bits,result);
    return result;
}

u32 w_drawing(WApi api,const u32 *a)
{
    u32 p=a[0],q=a[1],r=a[2];
    DC *dc=g_context(p);
    switch (api) {
    case A_CreateBitmapIndirect: {
        u32 args[]={rd32(p+4),rd32(p+8),rd16(p+16),rd16(p+18),rd32(p+20)};
        return g_extra(A_CreateBitmap,args,NULL);
    }
    case A_CreatePenIndirect: {
        u32 args[]={rd32(p),rd32(p+4),rd32(p+12)};
        return g_extra(A_CreatePen,args,NULL);
    }
    case A_CreateBrushIndirect: {
        u32 args[]={rd32(p+8),rd32(p+4),0,0};
        if (rd32(p)==BS_SOLID) return g_extra(A_CreateSolidBrush,args+1,NULL);
        if (rd32(p)==BS_HATCHED) return g_extra(A_CreateHatchBrush,args,NULL);
        if (rd32(p)==BS_PATTERN) return g_extra(A_CreatePatternBrush,args,NULL);
        return 0;
    }
    case A_CreateDiscardableBitmap: return w_gdi(A_CreateCompatibleBitmap,a);
    case A_GetTextExtentPoint32A: return w_gdi(A_GetTextExtentPointA,a);
    case A_SetPixelV: return w_gdi(A_SetPixel,a)!=UINT32_MAX;
    case A_GetBitmapBits: case A_SetBitmapBits: {
        Bitmap *b=p ? g_bitmap(p) : NULL;
        if (!b || (s32)q<0) return 0;
        u32 size=b->pitch*b->height,n=q<size ? q : size;
        if (!r && api==A_GetBitmapBits) return size;
        if (!n || !r) return 0;
        if (api==A_GetBitmapBits) memmove(w_ptr(r,n,1),w_ptr(b->bits,n,0),n);
        else memmove(w_ptr(b->bits,n,1),w_ptr(r,n,0),n);
        return n;
    }
    case A_SetBitmapDimensionEx: case A_GetBitmapDimensionEx: {
        Bitmap *b=p ? g_bitmap(p) : NULL;
        if (!b || (!q && api==A_GetBitmapDimensionEx)) return 0;
        u32 prev=api==A_SetBitmapDimensionEx ? a[3] : q;
        if (prev) memcpy(w_ptr(prev,8,1),&b->dimension,8);
        if (api==A_SetBitmapDimensionEx) memcpy(&b->dimension,a+1,8);
        return 1;
    }
    case A_ResizePalette: case A_SetPaletteEntries: case A_AnimatePalette: {
        Palette *pal=p ? g_palette(p) : NULL;
        if (!pal || q>256) return 0;
        if (api==A_ResizePalette) {
            if (q>pal->count) memset(pal->entries+4*pal->count,0,4*(q-pal->count));
            pal->count=q; return 1;
        }
        if (q>=pal->count) return 0;
        if (r>pal->count-q) r=pal->count-q;
        if (r) memcpy(pal->entries+4*q,w_ptr(a[3],4*r,0),4*r);
        return api==A_AnimatePalette ? 1 : r;
    }
    case A_GetCurrentObject:
        if (!dc) return 0;
        switch (q) {
        case OBJ_PEN: return dc->pen;
        case OBJ_BRUSH: return dc->brush;
        case OBJ_FONT: return dc->font;
        case OBJ_BITMAP: return dc->bitmap;
        case OBJ_PAL: return dc->palette;
        default: return 0;
        }
    case A_GetArcDirection: return dc ? dc->arc : 0;
    case A_GetTextCharacterExtra: return dc ? dc->extra : 0x80000000u;
    case A_GetDCOrgEx: case A_GetBrushOrgEx:
        if (!dc) return 0;
        memcpy(w_ptr(q,8,1),api==A_GetBrushOrgEx ? &dc->org : &dc->vo,8); return 1;
    case A_GetPath: w_error(120); return UINT32_MAX;
    case A_UpdateColors: return dc!=NULL;
    default: return g_extra(api,a,dc);
    }
}
