#pragma once
#include "w32_history.h"
#include "w32_packs.h"
#include <windows.h>
enum { DC_BITMAP=0x61000000, DC_PALETTE=0x62000000, DC_MEMORY=0x63000000,
       DC_DEFAULT_BITMAP=0x10015, DC_DEFAULT_PALETTE=0x1000f };
typedef struct {
    u32 id,width,height,pitch,bytes,bits,down;
    u8 colors[1024];
    SIZE dimension;
} Bitmap;
typedef struct { u32 id,count; u8 entries[1024]; } Palette;
typedef struct { u32 count; RECT rects[32]; } Region;
typedef struct {
    u32 id,bitmap,palette,use,format,font,color,bg,align,stretch,map;
    u32 pen,brush,bkmode,rop,fill,arc,extra,depth,borrowed;
    POINT point,vo,wo,org;
    SIZE ve,we;
    Region clip;
    u32 clipped,mapper,justify,breaks;
    FLOAT miter;
} DC;
#define DEFAULT_DC(handle,image) (DC){.id=(handle),.bitmap=(image),.palette=DC_DEFAULT_PALETTE, \
    .use=1,.font=0x1000d,.bg=0xffffff,.stretch=1,.map=1,.pen=0x10007,.brush=0x10000, \
    .miter=10.0f,.bkmode=2,.rop=13,.fill=1,.arc=1,.ve={1,1},.we={1,1}}


Bitmap *g_bitmap(u32 id);
Palette *g_palette(u32 id);
DC *g_context(u32 id);
int g_font_id(u32 id);
extern LOGFONTA g_fonts[64];
u32 g_extra(WApi api,const u32 *a,DC *dc);
u32 g_render(WApi api,const u32 *a,DC *dc);
void g_state(Snapshot *s);
void g_meta_state(Snapshot *s);
u32 g_metafile(WApi api,const u32 *a);
void g_font_media(void);
u32 g_memory_font(WApi api,const u32 *a);
void g_font_state(Snapshot *s);
void g_font_clear(void);
void g_close(void);
void g_discard(DC *dc);
HGDIOBJ g_object(u32 id);
HRGN g_region(const Region *r);
HRGN g_guest_region(u32 id);
