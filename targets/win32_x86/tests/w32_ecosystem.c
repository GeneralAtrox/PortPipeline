/* Synthetic guest. All calls cross the PE32 stdcall boundary. */
#include "w32_fixture.h"
#include "w32_loader.h"
#include "w32_calls.h"
#include <wchar.h>

static u32 wide(const wchar_t *s)
{
    u32 n=2*((u32)wcslen(s)+1),p=w_alloc(n);
    memcpy(w_ptr(p,n,1),s,n); return p;
}

static void paths(u32 p)
{
    u32 a=w_string(GUEST_ROOT "data\\games\\test.exe"),w=wide(L"" GUEST_ROOT "data\\games\\test.exe");
    CHECK(CALL(PathFindExtensionW,w)==w+36 && CALL(PathFindExtensionA,a)==a+18);
    CHECK(CALL(PathIsRelativeW,w)==0 && CALL(PathGetDriveNumberA,a)==2);
    CHECK(CALL(PathRemoveFileSpecA,a) && CALL(PathRemoveFileSpecW,w));
    CHECK(!strcmp(w_str(a),GUEST_ROOT "data\\games") && !wcscmp(w_utf16(w),L"" GUEST_ROOT "data\\games"));
    CHECK(CALL(PathCombineW,p,w,wide(L"..\\test.dat"))==p && !wcscmp(w_utf16(p),L"" GUEST_ROOT "data\\test.dat"));
    CHECK(CALL(PathMatchSpecW,p,wide(L"*.dat")) && !CALL(PathIsUNCW,p));
    CHECK(CALL(PathCanonicalizeA,p,w_string(GUEST_ROOT "a\\..\\z")) && !strcmp(w_str(p),GUEST_ROOT "z"));
    CHECK(CALL(GetTempPathW,0,0)==9 && CALL(GetTempPathW,64,p)==8 && !wcscmp(w_utf16(p),L"" GUEST_ROOT "Temp\\"));
    CHECK(CALL(GetWindowsDirectoryW,p,64)==10 && !wcscmp(w_utf16(p),L"" GUEST_ROOT "Windows"));
    CHECK(CALL(GetFileTitleW,w,p,6)==0 && !wcscmp(w_utf16(p),L"games"));
    u32 h=CALL(FindFirstFileExW,wide(L"" GUEST_ROOT "sample.exe"),0,p,0,0,0);
    CHECK(h!=UINT32_MAX && !_wcsicmp(w_utf16(p+44),L"sample.exe") && CALL(FindClose,h));
    u32 file=w_string("save.tmp"),to=w_string("save.bin");
    u32 out=CALL(CreateFileA,file,0x40000000,0,0,2,0,0);
    CHECK(out!=UINT32_MAX && CALL(CloseHandle,out) && CALL(MoveFileExA,file,to,0));
    out=CALL(CreateFileA,file,0x40000000,0,0,2,0,0);
    CHECK(out!=UINT32_MAX && CALL(CloseHandle,out));
    CHECK(!CALL(MoveFileExA,file,to,0) && CALL(MoveFileExW,wide(L"save.tmp"),wide(L"save.bin"),1));
    CHECK(CALL(DeleteFileA,to));
    CHECK(CALL(PathFileExistsW,wide(L"" GUEST_ROOT "sample.exe")) && !CALL(PathFileExistsA,w_string(GUEST_ROOT "missing")));
}

static void text(u32 p)
{
    u32 a=w_string("Abc"),s=wide(L"Abc");
    CHECK(CALL(CharUpperBuffA,a,3)==3 && CALL(CharUpperBuffW,s,3)==3);
    CHECK(!strcmp(w_str(a),"ABC") && !wcscmp(w_utf16(s),L"ABC"));
    CHECK(CALL(CharPrevW,s,CALL(CharNextW,s))==s && CALL(CharLowerW,'A')=='a');
    CHECK(CALL(CharToOemBuffW,s,p,3) && CALL(OemToCharBuffW,p,p+8,3) && rd16(p+12)=='C');
    CHECK(CALL(IsCharAlphaW,'Z') && !CALL(IsCharLowerA,'A'));
    CHECK(CALL(GetKeyboardLayoutNameW,p) && !wcscmp(w_utf16(p),L"00000409"));
    CHECK(CALL(MapVirtualKeyW,'A',0)==CALL(MapVirtualKeyA,'A',0));
    CHECK(CALL(GetSystemDefaultLCID,0)==1033 && CALL(GetUserDefaultLocaleName,p,6)==6);
    CHECK(CALL(CompareStringEx,p,1,s,UINT32_MAX,wide(L"abc"),UINT32_MAX,0,0,0)==2);
    CHECK(CALL(GetNumberFormatW,1033,0,wide(L"1234"),0,p,32)>0);
    CHECK(!wcscmp(w_utf16(p),L"1,234.00"));
    CALL(GetSystemTime,p);
    CHECK(CALL(SystemTimeToTzSpecificLocalTime,0,p,p+16) && !memcmp(w_ptr(p,16,0),w_ptr(p+16,16,0),16));
    CALL(GetStartupInfoW,p);
    CHECK(rd32(p)==68 && rd32(p+44)==256);
    CALL(GetNativeSystemInfo,p); CHECK(rd32(p+4)==4096);
    CHECK(CALL(GetTickCount64,0)==CALL(GetTickCount,0) && !w_thread->cpu.edx);
}

static void sync_calls(u32 p)
{
    u32 encoded=CALL(EncodePointer,p);
    CHECK(encoded!=p && CALL(DecodePointer,encoded)==p);
    CHECK(CALL(GetThreadId,CALL(GetCurrentThread,0))==CALL(GetCurrentThreadId,0));
    CHECK(CALL(GetProcessId,CALL(GetCurrentProcess,0))==1);
    CHECK(!CALL(SetProcessAffinityMask,UINT32_MAX,2) && CALL(SetProcessAffinityMask,UINT32_MAX,1));
    CALL(InitializeSListHead,p);
    CHECK(!CALL(InterlockedPushEntrySList,p,p+8));
    CHECK(CALL(InterlockedPushEntrySList,p,p+16)==p+8 && CALL(QueryDepthSList,p)==2);
    CHECK(CALL(InterlockedPopEntrySList,p)==p+16 && CALL(InterlockedFlushSList,p)==p+8);
    CHECK(!CALL(InterlockedExchangeAdd,p,8) && rd32(p)==8);
    CHECK(CALL(InitializeCriticalSectionEx,p,3,0) && CALL(SetCriticalSectionSpinCount,p,2)==3);
    CALL(InitializeSRWLock,p);
    CHECK(CALL(TryAcquireSRWLockShared,p) && !CALL(TryAcquireSRWLockExclusive,p));
    CALL(ReleaseSRWLockShared,p); CHECK(CALL(TryAcquireSRWLockExclusive,p)); CALL(ReleaseSRWLockExclusive,p);
    /* Supply the SDK arity independently of the X-macro counts. */
    u32 begin=w_export(w_module("kernel32"),"InitOnceBeginInitialize");
    CHECK(begin && invoke(begin,ARGS(p,0,p+8,p+12),4,0) && rd32(p+8));
    CHECK(CALL(InitOnceComplete,p,0,p+16));
    CHECK(invoke(begin,ARGS(p,1,p+8,p+12),4,0) && !rd32(p+8) && rd32(p+12)==p+16);
    u32 h=CALL(CreateEventExW,0,wide(L"ready"),1,0);
    CHECK(h && CALL(OpenEventA,0,0,w_string("ready"))==h);
    CHECK(CALL(SignalObjectAndWait,h,h,0,0)==0 && CALL(CloseHandle,h) && CALL(CloseHandle,h));
}

static void identity(u32 p)
{
    u32 name=wide(L"Software\\Wave"),root=0x80000001u;
    CHECK(!CALL(RegCreateKeyW,root,name,p) && !CALL(RegFlushKey,rd32(p)));
    CHECK(!CALL(RegCloseKey,rd32(p)) && !CALL(RegOpenKeyA,root,w_string("Software\\Wave"),p));
    CHECK(!CALL(RegCloseKey,rd32(p)) && !CALL(RegDeleteKeyW,root,name));
    CHECK(CALL(RegOpenKeyW,root,name,p)==2);
    memset(w_ptr(p,64,1),0,64); wr8(p+5,5);
    CHECK(CALL(InitializeSid,p+8,p,1) && CALL(GetSidLengthRequired,1)==12);
    wr32(CALL(GetSidSubAuthority,p+8,0),18);
    CHECK(CALL(IsValidSid,p+8) && !CALL(CopySid,8,p+24,p+8));
    CHECK(CALL(CopySid,12,p+24,p+8) && CALL(EqualSid,p+8,p+24));
    CHECK(!CALL(ImmGetDescriptionW,0,p,4) && !rd16(p));
    wr32(p,60); CHECK(!CALL(ShellExecuteExW,p) && rd32(p+32)==5);
    u32 token=p+160,size=p+164;
    CHECK(CALL(OpenProcessToken,UINT32_MAX,8,token));
    CHECK(!CALL(GetTokenInformation,rd32(token),1,0,0,size) && rd32(size)==24);
    CHECK(CALL(GetTokenInformation,rd32(token),1,p,24,size) && CALL(IsValidSid,rd32(p)));
    CHECK(CALL(LookupPrivilegeValueW,0,wide(L"SeShutdownPrivilege"),p) && rd32(p)==19);
    CHECK(CALL(CloseHandle,rd32(token)));
    u32 version=wide(L"kernel32.dll"),n=CALL(GetFileVersionInfoSizeExW,1,version,0);
    CHECK(n>92 && n==CALL(GetFileVersionInfoSizeA,w_string("kernel32.dll"),0));
    CHECK(CALL(GetFileVersionInfoExW,1,version,0,n,w_alloc(n)));
    u32 atom=CALL(GlobalAddAtomW,wide(L"example"));
    CHECK(atom && atom==CALL(GlobalFindAtomA,w_string("Example")));
    CHECK(CALL(GlobalGetAtomNameW,atom,p,32)==7 && !wcscmp(w_utf16(p),L"example"));
    CHECK(!CALL(GlobalDeleteAtom,atom));
    CHECK(CALL(RegisterClipboardFormatW,wide(L"abc"))==CALL(RegisterClipboardFormatA,w_string("abc")));
    u32 seq=CALL(GetClipboardSequenceNumber,0);
    CHECK(CALL(OpenClipboard,0) && CALL(EmptyClipboard,0) && CALL(CloseClipboard,0));
    CHECK(CALL(GetClipboardSequenceNumber,0)==seq+1);
    wr32(p,60); wr32(p+56,1);
    CHECK(!CALL(ShellExecuteExW,p) && rd32(p+32)==5 && !rd32(p+56));
    wr32(p,88);
    CHECK(!CALL(GetOpenFileNameW,p) && !CALL(CommDlgExtendedError,0));
    CHECK(!CALL(ImmGetDescriptionW,0x409,p,32) && !rd16(p));
    wr16(p,1);
    CHECK(!CALL(ImmGetIMEFileNameW,0x409,p,32) && !rd16(p));
    u32 mem=CALL(CoTaskMemRealloc,0,16);
    CHECK(mem); memcpy(w_ptr(mem,16,1),w_ptr(p,16,0),16);
    mem=CALL(CoTaskMemRealloc,mem,256);
    CHECK(mem && CALL(IsEqualGUID,mem,p));
    wr32(mem,2);
    CHECK(!CALL(IsEqualGUID,mem,p) && !CALL(CoTaskMemRealloc,mem,0));
    u32 argv=CALL(CommandLineToArgvW,wide(L"app \"a b\" c"),p);
    CHECK(argv && rd32(p)==3 && !wcscmp(w_utf16(rd32(argv+4)),L"a b") && !CALL(LocalFree,argv));
}

static void arrays(u32 p)
{
    CHECK(w_export(w_module("oleaut32"),"#15")==w_export(w_module("oleaut32"),"SafeArrayCreate"));
    wr32(p,2); wr32(p+4,UINT32_MAX); wr32(p+8,3); wr32(p+12,1);
    u32 sa=CALL(SafeArrayCreate,3,2,p);
    CHECK(sa && CALL(SafeArrayGetDim,sa)==2 && CALL(SafeArrayGetElemsize,sa)==4);
    CHECK(!CALL(SafeArrayGetLBound,sa,1,p) && rd32(p)==UINT32_MAX);
    CHECK(!CALL(SafeArrayGetUBound,sa,2,p+4) && rd32(p+4)==3);
    wr32(p+8,42);
    CHECK(!CALL(SafeArrayPutElement,sa,p,p+8));
    CHECK(!CALL(SafeArrayAccessData,sa,p+12) && rd32(rd32(p+12)+16)==42);
    CHECK(CALL(SafeArrayDestroy,sa)==0x8002000du && !CALL(SafeArrayUnaccessData,sa));
    CHECK(!CALL(SafeArrayCopy,sa,p+16) && !CALL(SafeArrayDestroy,sa));
    sa=rd32(p+16);
    CHECK(!CALL(SafeArrayGetElement,sa,p,p+20) && rd32(p+20)==42);
    wr32(p,2); CHECK(CALL(SafeArrayGetElement,sa,p,p+20)==0x8002000bu);
    CHECK(!CALL(SafeArrayDestroy,sa));
    wr32(p,1); wr32(p+4,2);
    sa=CALL(SafeArrayCreate,3,1,p);
    CHECK(sa && !CALL(SafeArrayPutElement,sa,p+4,p));
    wr32(p,4);
    CHECK(!CALL(SafeArrayRedim,sa,p) && !CALL(SafeArrayGetElement,sa,p+4,p+8) && rd32(p+8)==1);
    CHECK(!CALL(SafeArrayGetUBound,sa,1,p) && rd32(p)==5 && !CALL(SafeArrayDestroy,sa));
    wr32(p,2);
    sa=CALL(SafeArrayCreateVector,8,2,1);
    u32 str=CALL(SysAllocString,wide(L"keep"));
    CHECK(!CALL(SafeArrayPutElement,sa,p,str)); CALL(SysFreeString,str);
    CHECK(!CALL(SafeArrayGetElement,sa,p,p+4) && !wcscmp(w_utf16(rd32(p+4)),L"keep"));
    CALL(SysFreeString,rd32(p+4)); CHECK(!CALL(SafeArrayDestroy,sa));
}

static void devices(u32 p)
{
    CHECK(!CALL(waveOutGetDevCapsA,0,p,52) && !CALL(waveOutGetDevCapsW,0,p+64,84));
    CHECK(rd32(p+40)==rd32(p+136) && !wcscmp(w_utf16(p+72),L"Virtual Speakers"));
    CHECK(!CALL(waveOutGetErrorTextW,5,p,5) && !wcscmp(w_utf16(p),L"Inva"));
    CHECK(!CALL(WSAStartup,0x202,p));
    u32 event=CALL(WSACreateEvent,0); wr32(p,event);
    CHECK(event && CALL(WSAWaitForMultipleEvents,1,p,0,0,0)==258 && CALL(WSASetEvent,event));
    CHECK(!CALL(WSAWaitForMultipleEvents,1,p,0,0,0) && CALL(WSAResetEvent,event));
    CHECK(CALL(WSACloseEvent,event) && !CALL(WSACleanup,0));
    u32 dc=CALL(CreateCompatibleDC,0);
    memset(w_ptr(p,92,1),0,92); wr32(p,16); memcpy(w_ptr(p+28,12,1),L"Arial",12);
    u32 font=CALL(CreateFontIndirectW,p),old=CALL(SelectObject,dc,font);
    CHECK(font && old && CALL(GetObjectW,font,92,p)==92 && !wcscmp(w_utf16(p+28),L"Arial"));
    CHECK(CALL(GetTextMetricsW,dc,p) && rd32(p)>0 && CALL(GetTextExtentPointW,dc,wide(L"abc"),3,p));
    memset(w_ptr(p,16,1),0,16);
    CHECK(CALL(DrawTextW,dc,wide(L"abc"),UINT32_MAX,p,0x400) && rd32(p+8)>0);
    CHECK(CALL(SelectObject,dc,old)==font && CALL(DeleteObject,font) && CALL(DeleteDC,dc));
}

void xb_fn_00101000(XbCpu *c)
{
    u32 p=w_alloc(1024);
    paths(p); text(p); sync_calls(p); identity(p); arrays(p); devices(p);
    u32 h=CALL(CreateWindowExW,0,0x80,0,0,0,0,100,100,0,0,0,0);
    CHECK(h && CALL(SetWindowTextW,h,wide(L"abc")) && CALL(GetWindowTextA,h,p,10)==3);
    CHECK(!strcmp(w_str(p),"abc") && CALL(GetWindowTextW,h,p,3)==2 && !wcscmp(w_utf16(p),L"ab"));
    CHECK(CALL(FindWindowW,0,wide(L"abc"))==h && CALL(GetDpiForWindow,h)==96);
    CHECK(CALL(PostMessageW,h,0x401,1,2) && CALL(GetMessageW,p,h,0x401,0x401));
    CHECK(rd32(p+8)==1 && rd32(p+12)==2);
    u32 index=CALL(FlsAlloc,0),sa=CALL(SafeArrayCreateVector,19,0,1);
    CHECK(index!=UINT32_MAX && sa);
    wr32(p,0);
    for (u32 i=1;i<=4;++i) {
        CHECK(CALL(FlsGetValue,index)==i-1 && CALL(FlsSetValue,index,i));
        CHECK(!CALL(SafeArrayGetElement,sa,p,p+4) && rd32(p+4)==i-1);
        wr32(p+4,i); CHECK(!CALL(SafeArrayPutElement,sa,p,p+4));
        u32 pixels[16]={0x123456,CALL(FlsGetValue,index),rd32(p+4)};
        w_present_dib(0,4,4,(const u8 *)pixels,NULL);
        w_park();
    }
    CHECK(!CALL(SafeArrayDestroy,sa) && CALL(FlsFree,index) && CALL(DestroyWindow,h));
    w_abi(c,0,0);
}
