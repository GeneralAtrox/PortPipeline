#include "w32_fixture.h"
#include "w32_calls.h"
#include "w32_history.h"
static u32 copy(const void *bytes,u32 n)
{
    u32 p=w_alloc(n);
    memcpy(w_ptr(p,n,1),bytes,n);
    return p;
}

#define DATA(...) copy(ARGS(__VA_ARGS__),sizeof ARGS(__VA_ARGS__))

static u32 block(XbCpu *c)
{
    return rd32(rd32(c->fs_base+44)+4*rd32(0x105080));
}

void xb_fn_00101010(XbCpu *c)
{
    u32 why=rd32(c->esp+8),p=block(c);
    CHECK(rd32(c->esp+4)==0x100000 && rd32(p)==42 && !rd32(p+8));
    if (why==1 || why==2) { CHECK(rd32(p+4)==23); wr32(p+4,why); }
    if (why==3) CHECK(rd32(p+4)==9);
    if (!why) { CHECK(rd32(p+4)==1); fprintf(stderr,"TLS detach\n"); }
    w_abi(c,0,3);
}

void xb_fn_00101020(XbCpu *c)
{
    CHECK(rd32(block(c)+4)==2); wr32(block(c)+4,9);
    w_abi(c,0,1);
}

void xb_fn_00101030(XbCpu *c)
{
    CHECK(!rd32(c->esp+4) && rd32(c->esp+8)==2);
    wr32(rd32(c->esp+12),1);
    w_abi(c,0,3);
}

void xb_fn_00101040(XbCpu *c)
{
    if (rd32(c->esp+8)==0x110) {
        CHECK(rd32(c->esp+16)==53);
        wr32(0x1051f8,rd32(c->esp+4));
    }
    w_abi(c,1,4);
}

static void desktop_apis(u32 dlg,u32 out)
{
    CHECK(w_export(w_module("kernel32"),"lstrcmpi")==w_export(w_module("kernel32"),"lstrcmpiA"));
    CHECK(w_export(w_module("user32"),"IsDialogMessage")==w_export(w_module("user32"),"IsDialogMessageA"));
    CHECK(!w_export(w_module("gdi32"),"IsDialogMessage"));
    CHECK(w_export(w_module("shell32"),"SHBrowseForFolder")==w_export(w_module("shell32"),"SHBrowseForFolderA"));
    CHECK(w_export(w_module("shell32"),"SHGetPathFromIDList")==w_export(w_module("shell32"),"SHGetPathFromIDListA"));
    CHECK(!CALL(SHBrowseForFolderA,0) && !CALL(SHGetPathFromIDListA,0,out));
    CHECK(!CALL(SHGetMalloc,out));
    u32 alloc=rd32(out),mem=METHOD(alloc,3,64);
    CHECK(mem && METHOD(alloc,6,mem)>=64 && METHOD(alloc,7,mem)==1);
    CHECK(!METHOD(alloc,5,mem) && !ZERO(alloc,2));
    wr32(out,60);
    CHECK(CALL(GetWindowInfo,dlg,out) && rd32(out)==60);
    CHECK(CALL(InterlockedCompareExchange,out,42,61)==60 && rd32(out)==60);
    CHECK(CALL(InterlockedCompareExchange,out,42,60)==60 && rd32(out)==42);
    CHECK(CALL(MapVirtualKeyA,'A',0)==30 && CALL(MapVirtualKeyA,30,1)=='A');
    CHECK(CALL(MapVirtualKeyA,0xe01d,3)==163 && CALL(MapVirtualKeyA,163,4)==0xe01d);
    CHECK(CALL(MapVirtualKeyA,'Q',2)=='Q');
    CHECK(CALL(GetKeyboardState,out) && rd8(out+'Q')==(CALL(GetKeyState,'Q')>>8&128));
    CHECK(!CALL(EmptyClipboard,0) && CALL(OpenClipboard,dlg) && CALL(EmptyClipboard,0));
    u32 text=CALL(GlobalAlloc,0x42,8);
    CHECK(text && CALL(SetClipboardData,1,text)==text && CALL(CountClipboardFormats,0)==1);
    CHECK(CALL(GetClipboardData,1)==text && CALL(IsClipboardFormatAvailable,1));
    CHECK(CALL(EmptyClipboard,0) && !CALL(IsClipboardFormatAvailable,1) && CALL(CloseClipboard,0));
    u32 menu=CALL(CreateMenu,0),label=w_string("Open");
    CHECK(menu && CALL(AppendMenuA,menu,0,11,label));
    wr32(out,48); wr32(out+4,0x41); wr32(out+12,8); wr32(out+36,w_string("Close"));
    CHECK(CALL(SetMenuItemInfoA,menu,11,0,out));
    CHECK(CALL(GetMenuStringA,menu,11,out,32,0)==5 && !strcmp(w_str(out),"Close"));
    CHECK(CALL(GetMenuState,menu,11,0)==8 && CALL(DestroyMenu,menu));
}

void xb_fn_00101000(XbCpu *c)
{
    CHECK(rd32(block(c)+4)==1 && !rd32(0x1050e0));
    CHECK(invoke(0x105004,NULL,0,1)==1 && rd32(0x1050e0)==w_module("kernel32"));
    CHECK(invoke(0x105004,NULL,0,1)==1);
    u32 thread=CALL(CreateThread,0,0,0x101020,0,4,0);
    CHECK(thread && CALL(ResumeThread,thread)==1 && !CALL(WaitForSingleObject,thread,100));
    CHECK(rd32(block(c)+4)==1);
    u32 out=w_alloc(1024);
    u32 res=CALL(FindResourceA,0,1,6);
    CHECK(res && CALL(SizeofResource,0,res)==36 && CALL(LockResource,CALL(LoadResource,0,res))==0x1051a0);
    CHECK(CALL(LoadStringA,0,0,out,16)==2 && !strcmp(w_str(out),"OK"));
    CHECK(CALL(VirtualQuery,0x101000,out,28)==28 && rd32(out+24)==0x1000000);
    u32 file=CALL(CreateFileA,w_string("sample.exe"),0x80000000,1,0,3,0,0);
    CHECK(file!=UINT32_MAX);
    u32 overlapped=DATA(0,0,0,0,0);
    u32 io_event=CALL(CreateEventA,0,0,0,0);
    wr32(overlapped+16,io_event);
    CHECK(io_event && CALL(ReadFile,file,out,2,0,overlapped) && rd16(out)==0x5a4d);
    CHECK(CALL(GetOverlappedResult,file,overlapped,out+8,0) && rd32(out+8)==2);
    CHECK(!CALL(WaitForSingleObject,io_event,0) && CALL(CancelIo,file) && CALL(CloseHandle,io_event));
    CHECK(!CALL(CancelIo,0) && CALL(GetLastError,0)==6);
    wr32(overlapped+16,0);
    u32 find=CALL(FindFirstFileExA,w_string("sample.*"),1,out,0,0,2);
    CHECK(find!=UINT32_MAX && !rd8(out+304) && CALL(FindClose,find));
    CHECK(CALL(FindFirstFileExA,w_string("sample.*"),0,out,1,0,0)==UINT32_MAX);
    CHECK(CALL(ReadFileEx,file,out,2,overlapped,0x101030) && rd16(out)==0x5a4d && !rd32(overlapped));
    CHECK(CALL(SleepEx,0,1)==192 && rd32(overlapped)==1);
    u32 mapping=CALL(CreateFileMappingA,file,0,2,0,0,0);
    CHECK(mapping && CALL(CloseHandle,file));
    u32 view=CALL(MapViewOfFile,mapping,4,0,0,0);
    CHECK(view && rd16(view)==0x5a4d && CALL(CloseHandle,mapping) && CALL(UnmapViewOfFile,view));
    CHECK(CALL(CryptAcquireContextA,out,0,0,1,0xf0000000));
    u32 provider=rd32(out);
    CHECK(CALL(CryptCreateHash,provider,0x800c,0,0,out));
    u32 digest=rd32(out);
    wr32(out+32,32);
    CHECK(CALL(CryptHashData,digest,w_string("abc"),3,0));
    CHECK(CALL(CryptGetHashParam,digest,2,out,out+32,0) && rd32(out)==0xbf1678ba);
    CHECK(CALL(CryptDestroyHash,digest) && CALL(CryptReleaseContext,provider,0));
    CHECK(CALL(GetConsoleScreenBufferInfo,2,out) && rd16(out)==80 && rd16(out+2)==25);
    CHECK(CALL(FillConsoleOutputCharacterA,2,32,16,0,out) && rd32(out)==16);
    CHECK(CALL(SetPropA,1,w_string("name"),77) && CALL(RemovePropA,1,w_string("NAME"))==77);
    u32 im=CALL(ImmGetContext,1);
    CHECK(im && CALL(ImmSetOpenStatus,im,1) && CALL(ImmGetOpenStatus,im) && CALL(ImmReleaseContext,1,im));
    CHECK(CALL(OpenProcessToken,UINT32_MAX,8,out));
    u32 token=rd32(out);
    CHECK(CALL(AllocateAndInitializeSid,DATA(0,0x100),1,0,0,0,0,0,0,0,0,out));
    u32 sid=rd32(out),acl=out+64,sd=out+128;
    CHECK(CALL(InitializeAcl,acl,64,2) && CALL(AddAccessAllowedAce,acl,2,1,sid));
    CHECK(CALL(InitializeSecurityDescriptor,sd,1) && CALL(SetSecurityDescriptorDacl,sd,1,acl,0));
    wr32(out+16,8);
    CHECK(CALL(AccessCheck,sd,token,1,0,out,out+16,out+20,out+24) && rd32(out+24));
    CHECK(CALL(AccessCheck,sd,token,2,0,out,out+16,out+20,out+24) && !rd32(out+24));
    CHECK(!CALL(FreeSid,sid) && CALL(CloseHandle,token));
    CHECK(CALL(CreatePipe,out,out+4,0,16));
    u32 reader=rd32(out),writer=rd32(out+4);
    CHECK(CALL(WriteFile,writer,w_string("pipe"),4,out,0) && rd32(out)==4);
    CHECK(CALL(PeekNamedPipe,reader,0,0,0,out,0) && rd32(out)==4);
    CHECK(CALL(ReadFile,reader,out+8,4,out,0) && rd32(out+8)==0x65706970);
    CHECK(CALL(CloseHandle,reader) && CALL(CloseHandle,writer));
    CHECK(CALL(GetFullPathNameA,w_string("foo/../sample.exe"),260,out,out+264)==13);
    CHECK(!strcmp(w_str(rd32(out+264)),"sample.exe"));
    u32 dlg=CALL(CreateDialogIndirectParamA,0x100000,DATA(0,0,0,0,0,0,0),0,0x101040,53);
    desktop_apis(dlg,out);
    CHECK(dlg && dlg==rd32(0x1051f8) && CALL(EndDialog,dlg,0));
    fprintf(stderr,"core APIs passed\n");
    w_abi(c,0,0);
}
