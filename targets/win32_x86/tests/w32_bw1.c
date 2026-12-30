/* Synthetic, headless ABI exercise. No code or assets from the title. */
#include "w32_fixture.h"
#include "host.h"
#include "w32_calls.h"
#include "w32_history.h"
#include "w32_packs.h"
#include "base.h"

void bindings0(void); void bindings1(void); void bindings2(void); void bindings3(void);
void bindings4(void); void bindings5(void); void bindings6(void);

static u32 guid(const u32 *a)
{
    u32 p=w_alloc(16);
    memcpy(w_ptr(p,16,1),a,16);
    return p;
}

static u32 depths,adapters,ddraw;

void xb_fn_00101010(XbCpu *c)
{
    CHECK(!rd32(c->esp+4) && rd32(c->esp+16)==123);
    CHECK(*w_str(rd32(c->esp+8)) && *w_str(rd32(c->esp+12)));
    ++adapters;
    w_abi(c,1,4);
}

void xb_fn_00101020(XbCpu *c)
{
    u32 f=rd32(c->esp+4);
    u32 context=rd32(c->esp+8),bits=16+depths*8;
    CHECK(context==43 || context==44);
    CHECK(rd32(f)==32 && rd32(f+4)==0x400 && rd32(f+12)==bits);
    CHECK(!rd32(f+16) && rd32(f+20)==(UINT32_MAX>>(32-bits)) && !rd32(f+24));
    u32 desc=w_alloc(124),out=w_alloc(32);
    wr32(desc,124); wr32(desc+4,0x1007); wr32(desc+8,16); wr32(desc+12,16);
    memcpy(w_ptr(desc+72,32,1),w_ptr(f,32,0),32);
    wr32(desc+104,0x24000);
    CHECK(!METHOD(ddraw,6,desc,out,0));
    u32 surface=rd32(out);
    CHECK(!METHOD(surface,21,out) && !memcmp(w_ptr(f,32,0),w_ptr(out,32,0),32));
    CHECK(!ZERO(surface,2));
    ++depths;
    w_abi(c,context==43,2);
}

static void graphics(u32 p)
{
    depths=adapters=0;
    u32 bmp=CALL(CreateCompatibleBitmap,0,3,2);
    CHECK(bmp && CALL(GetBitmapBits,bmp,0,0)==24);
    wr32(p+20,0x456789);
    CHECK(CALL(SetBitmapBits,bmp,28,p)==24 && CALL(GetBitmapBits,bmp,24,p+32)==24);
    CHECK(rd32(p+52)==0x456789 && CALL(SetBitmapDimensionEx,bmp,150,90,p));
    CHECK(!rd32(p) && CALL(GetBitmapDimensionEx,bmp,p) && rd32(p)==150 && rd32(p+4)==90);
    CHECK(CALL(DeleteObject,bmp));
    u32 setup=w_ordinal(w_module("dsetup"),11);
    wr32(p+4,UINT32_MAX);
    CHECK(setup && invoke(setup,ARGS(p,p+4),2,0) && rd32(p)==0x40007 && !rd32(p+4));
    CHECK(!invoke(setup,ARGS(p,UINT32_MAX),2,0));
    CHECK(CALL(DirectDrawEnumerateA,0x105020,123)==0x80070057u);
    CHECK(!CALL(DirectDrawEnumerateA,0x101010,123) && adapters==1);
    CHECK(!CALL(DirectDrawCreate,0,p,0));
    u32 dd=rd32(p),dd2=guid(ARGS(0xb3a6f3e0,0x11cf2b43,0xaa00dea2,0x5633b900));
    CHECK(!METHOD(dd,0,dd2,p));
    u32 adapter=rd32(p);
    wr32(p,0x4000);
    CHECK(!METHOD(adapter,23,p,p+4,p+8) && rd32(p+4)==128u<<20 && rd32(p+8)==96u<<20);
    CHECK(!METHOD(adapter,23,p,0,p+8) && rd32(p+8)==96u<<20);
    CHECK(METHOD(adapter,23,p,0,0)==0x80070057u);
    CHECK(!ZERO(adapter,2) && !ZERO(dd,2));
    u32 iid=guid(ARGS(0x15e65ec0,0x11d23b9c,0x60002fb9,0x5bea9797));
    CHECK(!CALL(DirectDrawCreateEx,0,p,iid,0));
    dd=rd32(p);
    iid=guid(ARGS(0xf5049e77,0x11d24861,0xa00007a4,0xa82906c9));
    CHECK(!METHOD(dd,0,iid,p));
    u32 d3d=rd32(p),hal=guid(ARGS(0x84e63de0,0x11cf46aa,0x00006f81,0x6e1520c0));
    ddraw=dd;
    CHECK(METHOD(d3d,6,hal,0x105020,43)==0x80070057u);
    CHECK(!METHOD(d3d,6,hal,0x101020,43) && depths==3);
    depths=0;
    CHECK(!METHOD(d3d,6,hal,0x101020,44) && depths==1);
    CHECK(!ZERO(d3d,2) && !ZERO(dd,2));
}

static void input(u32 p)
{
    CHECK(!CALL(LoadLibraryA,w_string("feelit.dll")) && CALL(GetLastError,0)==126);
    CHECK(CALL(GetProcAddress,CALL(LoadLibraryA,w_string("dinput.dll")),w_string("DirectInputCreateA")));
    CHECK(!CALL(DirectInputCreateA,w_base,0x700,p,0) && !ZERO(rd32(p),2));
    u32 cls=guid(ARGS(0x25e609e0,0x11cfb259,0x4544c7bf,0x5453));
    u32 iid=guid(ARGS(0x89521360,0x11cfaa8a,0x4544c7bf,0x5453));
    CHECK(!CALL(CoInitialize,0) && !CALL(CoCreateInstance,cls,0,1,iid,p));
    u32 di=rd32(p);
    CHECK(!METHOD(di,7,w_base,0x700));
    u32 mouse=guid(ARGS(0x6f1d2b60,0x11cfd5a0,0x4544c7bf,0x5453));
    CHECK(!METHOD(di,3,mouse,p,0));
    u32 dev=rd32(p);
    u32 ids[]={guid(ARGS(0x5944e682,0x11cfc92e,0x4544c7bf,0x5453)),
               guid(ARGS(0x57d7c6bc,0x11d32356,0xc0009d8e,0xae44684f))};
    for (u32 i=0;i<2;++i) CHECK(!METHOD(dev,0,ids[i],p) && rd32(p)==dev && ZERO(dev,2)==1);
    CHECK(!ZERO(dev,2) && !ZERO(di,2));
    iid=guid(ARGS(0x9a4cb684,0x11d3236d,0xc0009d8e,0xae44684f));
    CHECK(!CALL(CoCreateInstance,cls,0,1,iid,p));
    di=rd32(p);
    CHECK(!METHOD(di,7,w_base,0x700) && !ZERO(di,2));
    static const u32 unavailable[][8]={
        {0x5959df60,0x11d12911,0x200049b0,0x9a2630af,0x5959df62,0x11d12911,0x200049b0,0x9a2630af},
        {0x636b9f10,0x11d10c7d,0x2000b295,0x2174dcaf,0x6536115a,0x11d27b2d,0x000018ba,0x12ac75f8},
        {0xd2ac2892,0x11d1b39b,0x60000487,0xbdb19308,0x2ffaaca2,0x11d25dca,0xaa00a6af,0xb6d82400},
        {0xd2ac2881,0x11d1b39b,0x60000487,0xbdb19308,0x07d43d03,0x11d26523,0x60001d87,0xbdb19308},
        {0xd2ac2884,0x11d1b39b,0x60000487,0xbdb19308,0x2befc277,0x11d25497,0xa000cbbc,0xebe622c9}
    };
    for (u32 i=0;i<5;++i) {
        wr32(p,UINT32_MAX);
        cls=guid(unavailable[i]); iid=guid(unavailable[i]+4);
        CHECK(CALL(CoCreateInstance,cls,0,1,iid,p)==0x80040154u && !rd32(p));
    }
    CHECK(!CALL(LoadLibraryA,w_string("wmaudsdk.dll")) && CALL(GetLastError,0)==126);
    CALL(CoUninitialize,0);
}

static void profile(u32 p)
{
    u32 key=w_string("Software\\Lionhead Studios Ltd\\Black & White\\BWSetup");
    CHECK(!CALL(RegOpenKeyA,0x80000002,key,p));
    wr32(p+4,4);
    const char *size=host_arg("--game-size");
    int wide=size && !strcmp(size,"2560x1600x32");
    CHECK(!CALL(RegQueryValueExA,rd32(p),w_string("ScreenW"),0,0,p+8,p+4) && rd32(p+8)==(wide ? 2560u : size ? 1024u : 800u));
    CHECK(!CALL(RegQueryValueExA,rd32(p),w_string("ScreenH"),0,0,p+8,p+4) && rd32(p+8)==(wide ? 1600u : size ? 768u : 600u));
    CHECK(!CALL(RegQueryValueExA,rd32(p),w_string("ScreenD"),0,0,p+8,p+4) && rd32(p+8)==(size ? 32u : 16u));
    CHECK(!CALL(RegCloseKey,rd32(p)));
    CHECK(!CALL(RegOpenKeyA,0x80000001,w_string("Software\\Lionhead Studios Ltd\\Black & White"),p));
    u32 user=rd32(p);
    CHECK(!CALL(RegEnumKeyA,user,0,p+16,32) && !strcmp(w_str(p+16),"BWSetup"));
    CHECK(!CALL(RegQueryInfoKeyA,user,0,0,0,p+4,0,0,p+8,0,0,0,0) && rd32(p+4)==1 && rd32(p+8)==1);
    wr32(p+4,32); wr32(p+8,32);
    CHECK(!CALL(RegEnumValueA,user,0,p+16,p+4,0,0,p+64,p+8));
    CHECK(!strcmp(w_str(p+16),"FirstPlayerName") && !strcmp(w_str(p+64),"Player"));
    CHECK(!CALL(RegCreateKeyA,user,w_string("scratch"),p) && !CALL(RegDeleteKeyA,user,w_string("scratch")));
    CHECK(!CALL(RegCloseKey,user));
    u32 file=CALL(CreateFileA,w_string("Profiles\\Player\\1.sav"),0x40000000,0,0,2,0,0);
    CHECK(file!=UINT32_MAX && CALL(WriteFile,file,w_string("test"),4,p,0) && rd32(p)==4);
    CHECK(CALL(CloseHandle,file));
}

void movie_rewind(u32 p);

/* More memory than the arena holds, freed each time, a full message queue, and an image
 * file in both of LoadImage's forms. */
static void limits(u32 p)
{
    u32 heap=CALL(HeapCreate,0,0,0),sent=0;
    for (u32 i=0;i<400;++i) {
        u32 block=CALL(HeapAlloc,heap,0,(3u<<20)-i*4096);
        CHECK(block && CALL(HeapFree,heap,0,block));
    }
    while (CALL(PeekMessageA,p,0,0,0,1)) {}
    while (CALL(PostThreadMessageA,w_thread->tid,0x400+sent,sent,0)) ++sent;
    CHECK(sent==896 && CALL(GetLastError,0)==1816);
    for (u32 i=0;i<sent;++i) CHECK(CALL(PeekMessageA,p,0,0,0,1) && rd32(p+4)==0x400+i && rd32(p+8)==i);
    CHECK(!CALL(PeekMessageA,p,0,0,0,1));
    for (u32 section=0;section<2;++section) {
        u32 image=CALL(LoadImageA,0,w_string("logo.bmp"),0,0,0,section ? 0x2010 : 0x10);
        CHECK(image && CALL(GetObjectA,image,24,p)==24 && rd32(p+4)==2 && rd32(p+8)==1);
        CHECK(rd16(p+18)==(section ? 24u : 32u) && CALL(GetBitmapBits,image,8,p+32)==8);
        CHECK((rd32(p+32)&0xffffff)==0x332211 && CALL(DeleteObject,image));
    }
    CHECK(!CALL(LoadImageA,0,w_string("none.bmp"),0,0,0,0x10));
}

static void audio(u32 p)
{
    CHECK(!CALL(waveInGetNumDevs,0) && CALL(waveInOpen,p,0,0,0,0,0)==2);
    CHECK(!CALL(waveOutGetVolume,0,p) && rd32(p)==UINT32_MAX);
    CHECK(!CALL(DirectSoundCreate,0,p,0));
    u32 ds=rd32(p),desc=w_alloc(20);
    wr32(desc,20); wr32(desc+4,1);
    CHECK(!METHOD(ds,3,desc,p,0));
    u32 buffer=rd32(p);
    CHECK(ZERO(ds,1)==3 && ZERO(ds,2)==2 && ZERO(ds,2)==1);
    CHECK(!ZERO(buffer,2));
    u32 info=w_alloc(72),mem=w_alloc(32);
    wr32(info+4,0x204d454d); wr32(info+20,32); wr32(info+24,mem);
    u32 h=CALL(mmioOpenA,0,info,0x1002);
    wr32(p,0x61746164); wr32(p+4,0);
    CHECK(h && !CALL(mmioCreateChunk,h,p,0) && CALL(mmioWrite,h,w_string("abc"),3)==3);
    CHECK(!CALL(mmioAscend,h,p,0) && rd32(mem+4)==3 && rd32(mem+8)==0x636261);
    CHECK(!CALL(mmioClose,h,0));
    h=CALL(mmioOpenA,w_string("Profiles\\Player\\test.riff"),0,0x1002);
    CHECK(h && !CALL(mmioCreateChunk,h,p,0) && CALL(mmioWrite,h,w_string("abc"),3)==3);
    CHECK(!CALL(mmioAscend,h,p,0) && !CALL(mmioClose,h,0));
    u32 src=w_alloc(18),dst=w_alloc(18),hdr=w_alloc(84);
    wr32(src,0x10001); wr32(src+4,8000); wr32(src+8,8000); wr32(src+12,0x80001);
    wr32(dst,0x10001); wr32(dst+4,8000); wr32(dst+8,16000); wr32(dst+12,0x100002);
    CHECK(!CALL(acmFormatSuggest,0,src,dst,18,15u<<16) && rd16(dst)==1 && rd16(dst+14)==16);
    CHECK(!CALL(acmStreamOpen,p,0,src,dst,0,0,0,4));
    h=rd32(p);
    CHECK(!CALL(acmStreamSize,h,16,p,0) && rd32(p)>=32);
    wr32(hdr,84); wr32(hdr+12,w_alloc(16)); wr32(hdr+16,16);
    wr32(hdr+24,0xfeedbeef); wr32(hdr+40,0x12345678);
    wr32(hdr+28,w_alloc(64)); wr32(hdr+32,64);
    CHECK(!CALL(acmStreamPrepareHeader,h,hdr,0) && !CALL(acmStreamConvert,h,hdr,0x30));
    CHECK(rd32(hdr+20)==16 && rd32(hdr+36)==32 && rd32(hdr+32)==64);
    CHECK(rd32(hdr+24)==0xfeedbeef && rd32(hdr+40)==0x12345678);
    CHECK(CALL(acmStreamClose,h,0)==11);
    CHECK(!CALL(acmStreamUnprepareHeader,h,hdr,0) && !CALL(acmStreamClose,h,0));
}

void xb_fn_00101000(XbCpu *c)
{
    bindings0(); bindings1(); bindings2(); bindings3(); bindings4(); bindings5(); bindings6();
    CHECK(!CALL(LoadLibraryA,w_string("Plug Ins\\LanguageR.dll")) && CALL(GetLastError,0)==126);
    u32 mfc=CALL(LoadLibraryA,w_string("MFC42D.dll"));
    CHECK(mfc==0x10700000 && !CALL(GetProcAddress,mfc,255));
    CHECK(CALL(GetProcAddress,mfc,256)==mfc+0x1000);
    CHECK(CALL(GetProcAddress,mfc,3524)==mfc+0x50f0 && CALL(GetProcAddress,mfc,3552)==mfc+0x50fc);
    CHECK(CALL(FreeLibrary,mfc));
    CHECK(!CALL(LoadLibraryA,w_string("LanguageR.dll")) && CALL(GetLastError,0)==126);
    CHECK(!CALL(LoadLibraryA,w_string("LHMultiplayerD.dll")) && CALL(GetLastError,0)==126);
    CHECK(!w_code_page(0x105020) && !w_checked_setter(0x105080));
    Snapshot saved={0};
    w_state_mem(&saved);
    CHECK(w_checked_setter(0x105020) && !w_checked_setter(0x105021));
    CHECK(invoke(0x105004,ARGS(0x1234),1,1)==0x3412);
    CHECK(rd32(0x105010)==w_module("ws2_32") && rd32(0x105004)==w_export(w_module("ws2_32"),"htons"));
    for (u32 n=1;n<3;++n) {
        w_callback(0x105020,&n,1,1);
        for (u32 i=0;i<4;++i) CHECK(rd32(0x105084+32*i)==n);
    }
    saved.load=1; saved.at=0; w_state_mem(&saved); free(saved.bytes);
    CHECK(!rd32(0x105010) && rd32(0x105004)==0x80000001);
    for (u32 i=0;i<4;++i) CHECK(rd32(0x105084+32*i)==0x12345678);
    u32 p=w_alloc(256);
    u32 context=CALL(ImmCreateContext,0);
    CHECK(context && CALL(ImmSetCompositionWindow,context,p) && CALL(ImmDestroyContext,context));
    CHECK(!CALL(InternetGetConnectedState,p,0) && rd32(p)==0x20);
    CHECK(!CALL(IsNetworkAlive,p) && !rd32(p));
    CHECK(!CALL(RasEnumConnections,0,p,p+4) && !rd32(p) && !rd32(p+4));
    CHECK(!CALL(RasEnumConnectionsA,0,p,p+4) && !rd32(p) && !rd32(p+4));
    CHECK(!CALL(InternetOpenA,0,0,0,0,0) && CALL(GetLastError,0)==12029);
    graphics(p); input(p); profile(p); audio(p); limits(p);
    CHECK(CALL(GetVolumeInformationA,w_string("D:\\"),p,4,0,0,p+8,p+16,5));
    CHECK(!strcmp(w_str(p),"BNW") && !strcmp(w_str(p+16),"CDFS") && (rd32(p+8)&0x80000));
    movie_rewind(p);
    fprintf(stderr,"BW1 passed\n");
    w_abi(c,0,0);
}
