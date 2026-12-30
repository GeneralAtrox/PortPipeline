/* Exercise guest vtables and x86 stack cleanup through the real dispatcher. */
#include "w32_fixture.h"
#include "w32_calls.h"
#include <wchar.h>
void bindings0(void);
void bindings1(void);
void bindings2(void);

static u32 wide(const wchar_t *s)
{
    u32 n=2+2*(u32)wcslen(s),p=w_alloc(n);
    memcpy(w_ptr(p,n,1),s,n); return p;
}

static u32 guid(u32 a,u32 b,u32 c,u32 d)
{
    u32 p=w_alloc(16);
    memcpy(w_ptr(p,16,1),ARGS(a,b,c,d),16); return p;
}

static u32 callbacks;
void xb_fn_00101010(XbCpu *c)
{
    CHECK(rd32(c->esp+12)==77);
    u32 msg=rd32(c->esp+8);
    CHECK(msg>=0x3bb && msg<=0x3bd);
    callbacks|=1u<<(msg-0x3bb);
    w_abi(c,0,5);
}

void xb_fn_00101020(XbCpu *c)
{
    w_abi(c,CALL(DefWindowProcW,rd32(c->esp+4),rd32(c->esp+8),rd32(c->esp+12),rd32(c->esp+16)),4);
}

#define DOCS L"C:" L"\\Documents"
static void windows(u32 p)
{
    u32 k=wide(L"Software\\Microsoft\\Microsoft Games\\Fable\\1.0");
    CHECK(!CALL(RegOpenKeyExW,0x80000002,k,0,1,p));
    u32 key=rd32(p),lang=wide(L"LangID");
    wr32(p,4);
    CHECK(!CALL(RegQueryValueExW,key,lang,0,p+4,p+8,p) && rd32(p+8)==1033);
    wr32(p,8);
    CHECK(!CALL(RegQueryValueExW,key,wide(L"SetupPath"),0,0,p+8,p) && rd32(p)==8);
    CHECK(!wcscmp(w_utf16(p+8),L"C:" L"\\"));
    CHECK(!CALL(RegSetValueExW,key,lang,0,4,p,4));
    CHECK(!CALL(RegDeleteValueW,key,lang) && CALL(RegQueryValueExW,key,lang,0,0,0,p)==2);
    CHECK(!CALL(SHGetFolderPathW,0,5,0,0,p) && !wcscmp(w_utf16(p),DOCS));
    CHECK(CALL(CreateDirectoryW,wide(DOCS L"\\My Games"),0));
    CHECK(CALL(CreateDirectoryW,wide(DOCS L"\\My Games\\Fable"),0));
    CHECK(CALL(CreateDirectoryW,wide(DOCS L"\\My Games\\Fable\\Saves"),0));
    u32 name=wide(L"Fixture");
    memset(w_ptr(p,48,1),0,48); wr32(p,48); wr32(p+8,0x101020); wr32(p+40,name);
    CHECK(CALL(RegisterClassExW,p));
    u32 h=CALL(CreateWindowExW,0,name,name,0,0,0,640,480,0,0,w_base,0);
    CHECK(h && CALL(IsWindowUnicode,h));
    u32 msg=CALL(RegisterWindowMessageW,name);
    CHECK(msg>=0xc000 && CALL(PostThreadMessageW,1,msg,3,4));
    CHECK(CALL(PeekMessageW,p,UINT32_MAX,msg,msg,1) && rd32(p+8)==3);
    CHECK(!CALL(DispatchMessageW,p));
    CHECK(CALL(DestroyWindow,h));
}

static void sync_test(u32 p)
{
    u32 fiber=CALL(ConvertThreadToFiber,123);
    CHECK(fiber && rd32(fiber)==123 && rd32(w_thread->teb+16)==fiber);
    CHECK(!CALL(ConvertThreadToFiber,0) && CALL(GetLastError,0)==1280);
    CHECK(CALL(ConvertFiberToThread,0) && !rd32(w_thread->teb+16));
    u32 sem=CALL(CreateSemaphoreW,0,0,2,wide(L"s"));
    CHECK(sem && CALL(WaitForSingleObject,sem,0)==258);
    CHECK(CALL(ReleaseSemaphore,sem,2,p) && !rd32(p) && !CALL(ReleaseSemaphore,sem,1,0));
    CHECK(!CALL(WaitForSingleObject,sem,0) && CALL(CloseHandle,sem));
    u32 evt=CALL(CreateEventW,0,1,1,0);
    CHECK(CALL(ResetEvent,evt) && CALL(WaitForSingleObject,evt,0)==258 && CALL(CloseHandle,evt));
}

static void detector(u32 p)
{
    u32 cls=guid(0xa65b8071,0x42133bfe,0x1d495b9a,0xa71c46a4);
    u32 iid=guid(0x9c6b4cb0,0x49cc23f8,0xa545eda3,0xd2a60050);
    wr32(iid+12,0); CHECK(CALL(CoCreateInstance,cls,0,1,iid,p)==0x80004002u);
    wr32(iid+12,0xd2a60050);
    CHECK(!CALL(CoCreateInstance,cls,0,1,iid,p));
    u32 provider=rd32(p);
    memcpy(w_ptr(p,16,1),ARGS(16,111,0,0),16);
    CHECK(!METHOD(provider,3,p) && !METHOD(provider,4,p));
    u32 root=rd32(p);
    CHECK(!METHOD(root,5,wide(L"DxDiag_DisplayDevices.0"),p));
    u32 display=rd32(p);
    CHECK(!METHOD(display,8,wide(L"szVendorId"),p) && rd16(p)==8);
    CHECK(CALL(SysStringLen,rd32(p+8))==6 && !wcscmp(w_utf16(rd32(p+8)),L"0x1414"));
    CHECK(!CALL(VariantClear,p));
    CHECK(!METHOD(root,5,wide(L"DxDiag_SystemInfo"),p));
    u32 info=rd32(p);
    CHECK(!METHOD(info,8,wide(L"dwDirectXVersionMajor"),p) && rd32(p+8)==9);
    CHECK(!METHOD(root,5,wide(L"DxDiag_DirectSound.DxDiag_SoundDevices.0"),p));
    ZERO(rd32(p),2); ZERO(info,2); ZERO(display,2); ZERO(root,2); ZERO(provider,2);
    CHECK(!CALL(DirectDrawCreateEx,0,p,guid(0x15e65ec0,0x11d23b9c,0x60002fb9,0x5bea9797),0));
    u32 dd=rd32(p);
    CHECK(!METHOD(dd,27,p,0) && rd32(p+1032)==0x1414);
    ZERO(dd,2);
}

static void playback(u32 p)
{
    u32 cls=guid(0xe436ebb3,0x11ce524f,0x2000539f,0x70a70baf);
    u32 iid=guid(0x56a868a9,0x11ce0ad4,0x20003ab0,0x70a70baf);
    CHECK(!CALL(CoCreateInstance,cls,0,1,iid,p));
    u32 graph=rd32(p);
    CHECK(!METHOD(graph,0,guid(0x56a868b1,0x11ce0ad4,0x20003ab0,0x70a70baf),p));
    u32 control=rd32(p);
    CHECK(!METHOD(graph,0,guid(0x56a868b6,0x11ce0ad4,0x20003ab0,0x70a70baf),p));
    u32 events=rd32(p);
    CHECK(METHOD(graph,13,wide(L"missing.wmv"),0)==0x8004022fu);
    CHECK(METHOD(events,9,UINT32_MAX,p)==0x80004004u);
    CHECK(METHOD(graph,13,wide(L"intro.bik"),0)==0x80040240u);
    CHECK(!METHOD(graph,13,wide(L"clock.wmv"),0) && !ZERO(control,8));
    CHECK(METHOD(events,9,UINT32_MAX,p)==0x80004004u);
    CHECK(!ZERO(control,7));
    CHECK(METHOD(events,9,1,p)==0x80004004u);
    CHECK(!METHOD(events,9,50,p) && rd32(p)==1);
    CHECK(!METHOD(events,8,p,p+4,p+8,0) && rd32(p)==1);
    CHECK(METHOD(events,8,p,p+4,p+8,0)==0x80004004u);
    CHECK(!METHOD(graph,14,wide(L"clock.wmv"),0,p));
    u32 source=rd32(p);
    CHECK(!METHOD(source,11,wide(L"Output"),p));
    u32 pin=rd32(p);
    CHECK(!METHOD(pin,9,p) && rd32(p)==1);
    CHECK(!METHOD(graph,12,pin));
    CHECK(!METHOD(graph,11,pin,source));
    CHECK(!ZERO(pin,2) && !ZERO(source,2));
    CHECK(!METHOD(events,7,p));
    u32 signal=rd32(p);
    CHECK(!ZERO(control,7) && !CALL(WaitForSingleObject,signal,50));
    CHECK(!METHOD(events,8,p,p+4,p+8,0) && rd32(p)==1);
    CHECK(CALL(WaitForSingleObject,signal,0)==258);
    CHECK(!ZERO(control,7) && !ZERO(control,9));
    CHECK(METHOD(events,9,UINT32_MAX,p)==0x80004004u);
    ZERO(control,2); ZERO(events,2); CHECK(!ZERO(graph,2));
}

static void devices(u32 p)
{
    u32 iid=guid(0xbf798031,0x4da2483a,0x645d99aa,0x009736ed);
    CHECK(!CALL(DirectInput8Create,w_base,0x800,iid,p,0));
    u32 di=rd32(p);
    for (u32 pad=0;pad<2;++pad) {
        u32 id=guid(pad ? 0x6f1d2b70 : 0x6f1d2b60,0x11cfd5a0,0x4544c7bf,0x5453);
        CHECK(!METHOD(di,3,id,p,0));
        u32 device=rd32(p);
        CHECK(!METHOD(device,13,0,8));
        for (u32 size=pad ? 80 : 20;size>=16;size-=4) {
            memcpy(w_ptr(p,24,1),ARGS(24,16,2,size,0,0),24);
            CHECK(!METHOD(device,11,p) && !ZERO(device,7));
            wr32(p+size,0xff00);
            CHECK(!METHOD(device,9,size,p) && rd32(p+size)==0xff00);
            if (pad) CHECK(rd32(p+32)==UINT32_MAX);
            CHECK(!ZERO(device,8));
            if (pad) break;
        }
        ZERO(device,2);
    }
    ZERO(di,2);
}

static void sound(u32 p)
{
    CHECK(!CALL(LoadLibraryW,wide(L"OpenAL32.dll")) && !w_module("wrap_oal"));
    u32 cls=guid(0x47d4d946,0x11cf62e8,0x4544bc93,0x5453);
    u32 iid=guid(0x279afa83,0x11ce4981,0x200021a5,0x60e50baf);
    CHECK(!CALL(CoCreateInstance,cls,0,1,iid,p));
    u32 ds=rd32(p);
    CHECK(!METHOD(ds,10,0)); ZERO(ds,2);
    CHECK(!CALL(DllGetClassObject,cls,guid(1,0,0xc0,0x46000000),p));
    u32 factory=rd32(p);
    CHECK(!METHOD(factory,3,0,iid,p)); ZERO(rd32(p),2); ZERO(factory,2);
    CHECK(CALL(waveOutGetNumDevs,0)==1 && !CALL(waveOutGetDevCapsA,0,p,52));
    memcpy(w_ptr(p,16,1),ARGS(0x10001,8000,16000,0x100002),16);
    CHECK(!CALL(waveOutOpen,p+20,0,p,0x101010,77,0x30000));
    u32 wave=rd32(p+20),hdr=p+32;
    memset(w_ptr(hdr,32,1),0,32); wr32(hdr,p+64); wr32(hdr+4,4); wr32(p+64,0x40004000);
    CHECK(!CALL(waveOutPrepareHeader,wave,hdr,32) && !CALL(waveOutWrite,wave,hdr,32));
    w_advance(3);
    CHECK(!CALL(waveOutClose,wave) && callbacks==7 && w_nonzero_samples);
}

void xb_fn_00101000(XbCpu *c)
{
    bindings0(); bindings1(); bindings2();
    CHECK(!strcmp(w_tail,"guest fixture"));
    XbCpu test={0}; test.fcw=0xb7f;
    test.st[0]=(XbF80){1ull<<63,16383}; test.st[1]=(XbF80){1ull<<63,16318};
    xb_fop_st(&test,XB_FADD,0,1);
    CHECK(test.st[0].sig==(1ull<<63)+1);
    u32 p=w_alloc(2048);
    CHECK(!CALL(CoInitializeEx,0,0));
    sync_test(p); windows(p); detector(p); playback(p); devices(p); sound(p);
    CALL(CoUninitialize,0);
    w_abi(c,0,0);
}
