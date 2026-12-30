#include "w32_fixture.h"
#include "w32_calls.h"
#include "w32_history.h"
void bindings0(void);
void bindings1(void);
void bindings2(void);

void xb_fn_00101010(XbCpu *c)
{
    w_abi(c,CALL(DefWindowProcA,rd32(c->esp+4),rd32(c->esp+8),rd32(c->esp+12),rd32(c->esp+16)),4);
}

static void bitmap(u32 p)
{
    u32 res=CALL(FindResourceA,0,7,2);
    CHECK(res && CALL(SizeofResource,0,res)==48);
    u32 dib=CALL(LockResource,CALL(LoadResource,0,res));
    CHECK(dib && dib!=0x1051a0 && !w_span(0x1051a0,1,1));
    wr8(dib+44,1);
    CHECK(CALL(LoadResource,0,res)==dib && !rd8(0x1051a0+44));
    wr16(p,0x300); wr16(p+2,2); wr32(p+4,0xff); wr32(p+8,0xff00);
    u32 pal=CALL(CreatePalette,p),dc=CALL(CreateCompatibleDC,0),image=CALL(CreateCompatibleBitmap,dc,1,1);
    u32 old=CALL(SelectObject,dc,image),prev=CALL(SelectPalette,dc,pal,0);
    CHECK(old && prev && CALL(StretchDIBits,dc,0,0,1,1,0,0,1,1,dib+44,dib,1,0xcc0020)==1);
    CHECK(CALL(GetPixel,dc,0,0)==0xff);
    CHECK(CALL(SelectObject,dc,old)==image && CALL(SelectPalette,dc,prev,0)==pal);
    CHECK(CALL(DeleteObject,image) && CALL(DeleteObject,pal) && CALL(DeleteDC,dc));
}

static void buttons(u32 parent,u32 p)
{
    u32 cls=w_string("Button"),label=w_string("Select");
    u32 first=CALL(CreateWindowExA,0,cls,label,0x58000000,10,10,20,20,parent,10,w_base,0);
    u32 second=CALL(CreateWindowExA,0,cls,label,0x50020009,40,10,20,20,parent,11,w_base,0);
    CHECK(first && second && CALL(GetDlgItem,parent,11)==second);
    w_advance(30);
    CHECK(CALL(PeekMessageA,p,parent,0x111,0x111,1) && rd32(p+8)==11 && rd32(p+12)==second);
    CHECK(!CALL(PeekMessageA,p,parent,0x111,0x111,1) && CALL(SendMessageA,second,0xf0,0,0));
    CHECK(CALL(DestroyWindow,first) && CALL(DestroyWindow,second));
}

static u32 ui(u32 p)
{
    u32 name=w_string("MFC"),title=w_string("Guest");
    wr32(p+4,0x101010); wr32(p+16,w_base); wr32(p+36,name);
    CHECK(CALL(RegisterClassA,p));
    u32 hwnd=CALL(CreateWindowExA,0,name,title,0x10000000,0,0,1024,768,0,0,w_base,0);
    CHECK(hwnd && CALL(IsWindow,hwnd) && CALL(GetClassInfoA,w_base,name,p+80));
    CHECK(CALL(GetClassNameA,hwnd,p+128,16)==3 && !strcmp(w_str(p+128),"MFC"));
    u32 menu=CALL(CreateMenu,0);
    CHECK(menu && CALL(AppendMenuA,menu,0,42,title) && CALL(SetMenu,hwnd,menu));
    CHECK(CALL(GetMenu,hwnd)==menu && CALL(GetMenuItemID,menu,0)==42);
    CHECK(CALL(GetMenuStringA,menu,42,p+128,16,0)==5);
    CHECK(CALL(SetScrollRange,hwnd,0,0,100,0));
    CHECK(!CALL(SetScrollPos,hwnd,0,45,0) && CALL(GetScrollPos,hwnd,0)==45);
    CHECK(CALL(SetTimer,hwnd,5,10,0)==5);
    w_advance(11);
    CHECK(CALL(PeekMessageA,p+160,hwnd,0x113,0x113,1) && rd32(p+168)==5);
    CHECK(CALL(KillTimer,hwnd,5));
    u32 atom=CALL(GlobalAddAtomA,name);
    CHECK(atom && CALL(GlobalGetAtomNameA,atom,p+128,16)==3 && !CALL(GlobalDeleteAtom,atom));
    u32 file=w_string("test.ini"),key=w_string("value");
    CHECK(CALL(WritePrivateProfileStringA,name,key,w_string("37"),file));
    CHECK(CALL(GetPrivateProfileIntA,name,key,0,file)==37);
    u32 h=CALL(LocalAlloc,66,12),ptr=CALL(LocalLock,h);
    CHECK(ptr && CALL(GlobalHandle,ptr)==h && CALL(GlobalSize,h)==12);
    CHECK(!CALL(LocalUnlock,h) && !CALL(LocalFree,h));
    CHECK(w_export(w_module("comctl32"),"InitCommonControls"));
    CHECK(w_export(w_module("comdlg32"),"GetOpenFileNameA"));
    CHECK(!CALL(OleInitialize,0)); CALL(OleUninitialize,0);
    return hwnd;
}

static void audio(u32 hwnd,u32 p)
{
    u32 path=w_string("connect.wav"),file=CALL(mmioOpenA,path,0,0x10000);
    CHECK(file);
    wr32(p+8,0x45564157);
    CHECK(!CALL(mmioDescend,file,p,0,0x20) && rd32(p)==0x46464952);
    wr32(p+32,0x20746d66);
    CHECK(!CALL(mmioDescend,file,p+32,p,16) && rd32(p+36)==16);
    CHECK(CALL(mmioRead,file,p+64,16)==16 && rd32(p+68)==8000);
    CHECK(!CALL(mmioAscend,file,p+32,0));
    wr32(p+32,0x61746164);
    CHECK(!CALL(mmioDescend,file,p+32,p,16) && rd32(p+36)==1600);
    CHECK(!CALL(mmioGetInfo,file,p+96,0));
    u32 buf=rd32(p+124);
    CHECK(rd16(buf)==0x4000);
    wr32(p+124,buf+2);
    CHECK(!CALL(mmioSetInfo,file,p+96,0) && CALL(mmioSeek,file,0,1)==46);
    CHECK(!CALL(mmioAdvance,file,p+96,0) && !CALL(mmioClose,file,0));
    CHECK(CALL(auxGetNumDevs,0)==1 && !CALL(auxGetDevCapsA,0,p,48));
    CHECK(rd16(p+40)==1 && rd32(p+44)==3 && !CALL(auxSetVolume,0,0));
    wr32(p+8,0x204);
    u32 err=CALL(mciSendCommandA,0,0x803,0x3002,p);
    if (err) { CHECK(err==276); return; }
    u32 id=rd32(p+4);
    wr32(p+4,10);
    CHECK(!CALL(mciSendCommandA,id,0x80d,0x402,p));
    wr32(p+8,1); wr32(p+12,2);
    CHECK(!CALL(mciSendCommandA,id,0x814,0x112,p) && rd32(p+4)>0);
    u32 end=(rd32(p+4)<<8)|2;
    wr32(p,hwnd); wr32(p+4,2);
    CHECK(!CALL(mciSendCommandA,id,0x807,8,p));
    wr32(p+8,end);
    CHECK(!CALL(mciSendCommandA,id,0x806,13,p));
    w_advance(5);
    CHECK(!w_nonzero_samples);
    CHECK(!CALL(auxSetVolume,0,UINT32_MAX));
    w_advance(20);
    CHECK(w_nonzero_samples && !CALL(mciSendCommandA,id,0x809,0,0));
    wr32(p+8,4); CHECK(!CALL(mciSendCommandA,id,0x814,0x100,p) && rd32(p+4)==529);
    CHECK(!CALL(mciSendCommandA,id,0x855,0,0));
    w_advance(105);
    CHECK(CALL(PeekMessageA,p,hwnd,0x3b9,0x3b9,1) && rd32(p+8)==1 && rd32(p+12)==id);
    CHECK(!CALL(mciSendCommandA,id,0x804,0,0));
    CHECK(!CALL(mciSendStringA,w_string("open waveaudio!connect.wav alias connectsound buffer 8 wait"),0,0,0));
    CHECK(!CALL(mciSendStringA,w_string("play connectsound"),0,0,0));
    u64 before=w_nonzero_samples;
    w_advance(10);
    CHECK(w_nonzero_samples>before && !CALL(mciSendStringA,w_string("close connectsound wait"),0,0,0));
    fprintf(stderr,"OGG and WAV passed\n");
}

static void drawing(u32 p)
{
    memset(w_ptr(p,2048,1),0,2048);
    CHECK(!CALL(DirectDrawCreate,0,p,0));
    u32 dd=rd32(p),desc=p+64,colors=p+512;
    CHECK(!METHOD(dd,21,1024,768,8));
    wr32(desc,108); wr32(desc+104,512);
    CHECK(!METHOD(dd,6,desc,p+4,0));
    u32 primary=rd32(p+4);
    wr32(colors+4,255); wr32(colors+8,0xff00);
    CHECK(!METHOD(dd,5,4,colors,p+8,0));
    u32 pal=rd32(p+8);
    CHECK(!METHOD(primary,31,pal));
    wr32(desc+104,64); wr32(desc+8,8); wr32(desc+12,8);
    CHECK(!METHOD(dd,6,desc,p+12,0));
    u32 sprite=rd32(p+12);
    CHECK(!METHOD(sprite,25,0,desc,0,0));
    wr8(rd32(desc+36)+1,1);
    CHECK(!METHOD(sprite,32,0) && !METHOD(sprite,29,8,p+24));
    CHECK(!METHOD(primary,17,p+16));
    u32 dc=rd32(p+16),brush=CALL(CreateSolidBrush,0xff00);
    CHECK(CALL(GetDeviceCaps,dc,12)==8 && CALL(GetSystemPaletteEntries,dc,0,3,p+200)==3);
    CHECK(rd32(p+208)==0xff00 && CALL(SaveDC,dc)==1);
    CHECK(CALL(IntersectClipRect,dc,0,0,3,3)==2);
    CHECK(CALL(SetRect,p+256,0,0,20,20) && CALL(FillRect,dc,p+256,brush));
    CHECK(CALL(GetTextExtentPointA,dc,w_string("Map"),3,p+200) && rd32(p+200)>0);
    CHECK(CALL(RestoreDC,dc,UINT32_MAX) && CALL(DeleteObject,brush));
    u32 meta=CALL(CreateMetaFileA,0);
    CHECK(meta && CALL(SetBkMode,meta,1) && CALL(CloseMetaFile,meta)==meta);
    u32 copy=CALL(CopyMetaFileA,meta,0);
    CHECK(copy && CALL(PlayMetaFile,dc,copy) && CALL(GetBkMode,dc)==1);
    CHECK(CALL(DeleteMetaFile,copy) && CALL(DeleteMetaFile,meta));
    u32 region=CALL(CreateRectRgn,0,0,2,2),other=CALL(CreateRectRgn,1,1,4,4);
    CHECK(region && other && CALL(CombineRgn,region,region,other,1)==2);
    CHECK(CALL(SelectClipRgn,dc,region)==2 && !CALL(PtVisible,dc,0,0) && CALL(PtVisible,dc,1,1));
    CHECK(CALL(DeleteObject,region) && CALL(DeleteObject,other));
    CHECK(!METHOD(primary,26,dc) && !METHOD(primary,7,0,0,sprite,0,1));
    CHECK(w_display.width==1024 && w_display.height==768);
    CHECK(w_display.pixels[0]==0xff00 && w_display.pixels[1]==0xff0000 && !w_display.pixels[3]);
    wr32(colors+4,0xff0000);
    CHECK(!METHOD(pal,6,0,1,1,colors+4) && w_display.pixels[1]==255);
    w_focus(0); CHECK(ZERO(primary,24)==0x887601c2u && ZERO(primary,27)==0x887601c2u);
    w_focus(1); CHECK(!ZERO(primary,27) && !ZERO(primary,24));
    ZERO(sprite,2); ZERO(primary,2); ZERO(pal,2); ZERO(dd,2);
}

void xb_fn_00101000(XbCpu *c)
{
    bindings0(); bindings1(); bindings2();
    CHECK(w_module("wr3fix")==w_module("gdi32") && w_module("cdaud")==w_module("winmm"));
    CHECK(w_ordinal(w_module("dplayx"),1)==(0x90000000u|A_DirectPlayCreate));
    CHECK(w_ordinal(w_module("dplayx"),2)==(0x90000000u|A_DirectPlayEnumerateA));
    CHECK(w_ordinal(w_module("dplayx"),4)==(0x90000000u|A_DirectPlayLobbyCreateA));
    u32 p=w_alloc(4096);
    CHECK(!CALL(DirectPlayEnumerateA,0x101010,0));
    CHECK(CALL(DirectPlayCreate,0,p,0)==0x80004001u && !rd32(p));
    CHECK(CALL(DirectPlayLobbyCreateA,0,p,0,0,0)==0x80004001u && !rd32(p));
    u32 hwnd=ui(p);
    buttons(hwnd,p); bitmap(p);
    audio(hwnd,p+2048); drawing(p);
    fprintf(stderr,"indexed guest passed\n");
    w_abi(c,0,0);
}
