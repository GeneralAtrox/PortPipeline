/* Wide entry points share the pack's rewindable DC, bitmap and font IDs. */
#include "dc.h"

static u32 create_font(WApi api,const u32 *a)
{
    LOGFONTA font={0};
    WCHAR face[32]={0};
    if (api==A_CreateFontIndirectW) {
        memcpy(&font,w_ptr(a[0],28,0),28);
        memcpy(face,w_ptr(a[0]+28,62,0),62);
    } else {
        memcpy(&font,a,20);
        for (u32 i=0;i<8;++i) ((BYTE *)&font)[20+i]=(BYTE)a[5+i];
        if (a[13]) wcsncpy_s(face,32,w_utf16(a[13]),_TRUNCATE);
    }
    if (!WideCharToMultiByte(1252,0,face,-1,font.lfFaceName,32,NULL,NULL)) return w_error(87);
    u32 tmp=w_heap(A_GlobalAlloc,(u32[]){0,sizeof font});
    if (!tmp) return 0;
    memcpy(w_ptr(tmp,sizeof font,1),&font,sizeof font);
    u32 id=w_gdi(A_CreateFontIndirectA,(u32[]){tmp,0,0});
    w_heap(A_GlobalFree,&tmp); return id;
}

u32 w_gdi_wide(WApi api,const u32 *a)
{
    u32 id=a[0];
    switch (api) {
    case A_CreateFontW: case A_CreateFontIndirectW: return create_font(api,a);
    case A_GetObjectW: {
        if (!g_font_id(id)) return w_gdi(A_GetObjectA,a);
        if (!a[2]) return sizeof(LOGFONTW);
        if (a[1]<sizeof(LOGFONTW)) return 0;
        LOGFONTA *f=g_fonts+(id-0x64000000u);
        LOGFONTW font={0};
        memcpy(&font,f,28);
        MultiByteToWideChar(1252,0,f->lfFaceName,-1,font.lfFaceName,32);
        memcpy(w_ptr(a[2],sizeof font,1),&font,sizeof font); return sizeof font;
    }
    case A_GetTextMetricsW: {
        DC *dc=g_context(id);
        if (!dc || !a[1]) return w_error(6);
        HDC h=CreateCompatibleDC(NULL);
        if (!h) return w_error(8);
        HFONT f=g_font_id(dc->font) ? CreateFontIndirectA(g_fonts+(dc->font-0x64000000u)) : NULL;
        HGDIOBJ old=f ? SelectObject(h,f) : NULL;
        TEXTMETRICW m={0};
        BOOL ok=GetTextMetricsW(h,&m);
        if (ok) memcpy(w_ptr(a[1],sizeof m,1),&m,sizeof m);
        if (f) { SelectObject(h,old); DeleteObject(f); }
        DeleteDC(h); return (u32)ok;
    }
    case A_CreateDCW: return w_gdi(A_CreateICA,a);
    case A_GetTextExtentPointW: return w_gdi(A_GetTextExtentPoint32W,a);
    case A_TextOutW: {
        u32 args[]={id,a[1],a[2],0,0,a[3],a[4],0};
        return w_gdi(A_ExtTextOutW,args);
    }
    case A_GetDIBColorTable: {
        DC *dc=g_context(id);
        Bitmap *b=dc && dc->bitmap ? g_bitmap(dc->bitmap) : NULL;
        if (!b || b->bytes!=1 || a[1]>=256) return 0;
        u32 n=a[2]<256-a[1] ? a[2] : 256-a[1];
        for (u32 i=0;i<n;++i) {
            const u8 *rgb=b->colors+4*(i+a[1]);
            wr32(a[3]+4*i,((u32)rgb[0]<<16)|((u32)rgb[1]<<8)|rgb[2]);
        }
        return n;
    }
    case A_GdiFlush: return (u32)GdiFlush();
    default: return w_error(87);
    }
}
