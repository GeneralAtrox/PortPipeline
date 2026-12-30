#include "w32_fixture.h"
#include "w32_calls.h"
#include "w32_loader.h"
#include <wchar.h>

static u32 wide(const wchar_t *s)
{
    u32 n=2*(1+(u32)wcslen(s)),p=w_alloc(n);
    memcpy(w_ptr(p,n,1),s,n);
    return p;
}

static void hardware(u32 p)
{
    CHECK(rd32(0x102000)==0x0a280105 && rd32(0x102004) && rd32(0x102008) && rd32(0x10200c));
    CHECK(rd32(0x102108)==1u<<30 && rd32(0x102144)==4);
    u32 features[]={3,6,7,8,10},regs[4];
    for (u32 i=0;i<5;++i) CHECK(CALL(IsProcessorFeaturePresent,features[i]));
    xb_cpuid(1,0,regs);
    CHECK((regs[3]&0x06800110)==0x06800110 && CALL(IsProcessorFeaturePresent,2));
    xb_cpuid(0x80000001,0,regs);
    CHECK(regs[3]&0x100);
    CHECK(!CALL(IsProcessorFeaturePresent,999));
    u64 stamp=xb_rdtsc();
    w_advance(10);
    CHECK(xb_rdtsc()-stamp==20000000);
    CALL(GetSystemInfo,p);
    CHECK(rd32(p+4)==4096 && rd32(p+12)==W_LIMIT-1 && rd32(p+28)==65536);
    CALL(GlobalMemoryStatus,p);
    for (u32 i=0;i<6;++i) CHECK(rd32(p+8+4*i)==rd32(0x102108+8*i));
    wr32(p,156);
    CHECK(CALL(GetVersionExA,p) && rd32(p+4)==5 && rd32(p+8)==1 && rd16(p+148)==3);
    u32 mask=CALL(VerSetConditionMask,0,0,2,3);
    mask=CALL(VerSetConditionMask,mask,0,1,3);
    CHECK(CALL(VerifyVersionInfoA,p,3,mask,0));
    wr32(p+8,2);
    CHECK(!CALL(VerifyVersionInfoA,p,3,mask,0) && CALL(GetLastError,0)==1150);
    wr32(p+4,4); wr32(p+8,99);
    CHECK(CALL(VerifyVersionInfoA,p,3,mask,0));
    wr32(p,284);
    CHECK(CALL(GetVersionExW,p) && CALL(VerifyVersionInfoW,p,3,mask,0));
    CHECK(!wcscmp(w_utf16(p+20),L"Service Pack 3") && rd8(p+282)==1);
    CHECK(CALL(GetDiskFreeSpaceA,0,p,p+4,p+8,p+12));
    CHECK((u64)rd32(p)*rd32(p+4)*rd32(p+8)==17ull<<30);
    CHECK(CALL(GetDiskFreeSpaceW,0,p,p+4,p+8,p+12) && CALL(GetDiskFreeSpaceExA,0,p,0,0));
    CHECK(CALL(GetVolumeInformationW,wide(L"" GUEST_ROOT),p,8,0,0,0,p+32,8));
    CHECK(!wcscmp(w_utf16(p+32),L"NTFS") && CALL(GetDriveTypeA,0)==3);
    CHECK(CALL(GetDriveTypeW,wide(L"D:\\"))==1);
    CHECK(CALL(GetLocaleInfoA,0x400,0xe,p,32)==2 && !strcmp(w_str(p),"."));
    CHECK(CALL(GetLocaleInfoW,0x800,0xe,p,32)==2 && rd16(p)=='.');
    CHECK(!CALL(GetTimeZoneInformation,p) && !rd32(p) && !wcscmp(w_utf16(p+4),L"UTC"));
    CALL(GetSystemTimeAsFileTime,p);
    CHECK(rd32(p+4));
    CHECK(CALL(SetEnvironmentVariableA,w_string("mode"),w_string("test")));
    CHECK(CALL(GetEnvironmentVariableW,wide(L"MODE"),p,4)==5);
    CHECK(CALL(GetEnvironmentVariableW,wide(L"MODE"),p,5)==4 && !wcscmp(w_utf16(p),L"test"));
}

static void files(u32 p)
{
    CHECK(!rd32(0x102010) && !strcmp(w_str(0x102180),GUEST_ROOT "Documents"));
    CHECK(!CALL(SHGetFolderPathW,0,0x1a,0,0,p) && !wcscmp(w_utf16(p),L"" GUEST_ROOT "AppData"));
    CHECK(CALL(SHGetSpecialFolderPathA,0,p,26,1) && !strcmp(w_str(p),GUEST_ROOT "AppData"));
    CHECK(CALL(SHGetSpecialFolderPathW,0,p,28,1) && !wcscmp(w_utf16(p),L"" GUEST_ROOT "LocalAppData"));
    CHECK(!CALL(SHGetFolderPathW,0,35,0,0,p) && !wcscmp(w_utf16(p),L"" GUEST_ROOT "ProgramData"));
    CALL(lstrcatA,0x102180,w_string("\\profile.sav"));
    u32 f=CALL(CreateFileA,0x102180,0xc0000000,0,0,2,0,0);
    CHECK(f!=UINT32_MAX && CALL(WriteFile,f,w_string("safe"),4,p,0));
    u32 m=CALL(CreateFileMappingW,f,0,4,0,0,0);
    u32 v=CALL(MapViewOfFile,m,2,0,0,0);
    CHECK(v && rd32(v)==0x65666173);
    wr8(v+2,'v');
    CHECK(CALL(FlushViewOfFile,v+2,1) && CALL(UnmapViewOfFile,v));
    CHECK(CALL(SetFilePointer,f,0,0,1)==4 && CALL(CloseHandle,f) && CALL(CloseHandle,m));
    f=CALL(CreateFileA,w_string("archive.big"),0x80000000,1,0,3,0,0);
    CHECK(f!=UINT32_MAX && CALL(GetFileSize,f,p)==65540 && !rd32(p));
    CHECK(CALL(GetFileInformationByHandle,f,p) && rd32(p+28)==1 && rd32(p+36)==65540);
    /* BW2 uses SEC_COMMIT | PAGE_READONLY and a window into the archive. */
    m=CALL(CreateFileMappingA,f,0,0x08000002,0,0,0);
    CHECK(m && CALL(CloseHandle,f));
    CHECK(!CALL(MapViewOfFile,m,2,0,0,4) && !CALL(MapViewOfFile,m,4,0,10,4));
    v=CALL(MapViewOfFileEx,m,4,0,65536,0,0x41000000);
    CHECK(v==0x41000000 && rd32(v)==0x646e616c && !w_span(v,4,1));
    CHECK(CALL(CloseHandle,m) && CALL(UnmapViewOfFile,v) && !w_span(v,1,0));
    /* Halo's anonymous section uses mixed FILE_MAP_READ | FILE_MAP_WRITE. */
    m=CALL(CreateFileMappingA,UINT32_MAX,0,4,0,0x1c50,0);
    v=CALL(MapViewOfFile,m,6,0,0,0);
    CHECK(m && v && w_span(v,0x1c50,1) && CALL(CloseHandle,m) && CALL(UnmapViewOfFile,v));
    m=rd32(0x102018);
    v=CALL(MapViewOfFile,m,2,0,0,0);
    CHECK(m && v && !rd32(v));
    wr32(v,123);
    CHECK(CALL(UnmapViewOfFile,v));
    v=CALL(MapViewOfFile,m,4,0,0,4);
    CHECK(v && rd32(v)==123 && CALL(UnmapViewOfFile,v) && CALL(CloseHandle,m));
}

static u32 registry(u32 p)
{
    u32 key=rd32(0x102340),lang=w_string("Language");
    CHECK(!rd32(0x102014) && key);
    CHECK(!CALL(RegSetValueExA,key,lang,0,1,w_string("en_US"),6));
    CHECK(!CALL(RegCloseKey,key) && CALL(RegQueryValueExA,key,lang,0,0,0,p)==6);
    CHECK(!CALL(RegOpenKeyExW,0x80000001,wide(L"software\\startup"),0,1,p));
    u32 parent=rd32(p);
    wr32(p,32);
    CHECK(!CALL(RegEnumKeyExW,parent,0,p+8,p,0,0,0,0) && !wcscmp(w_utf16(p+8),L"Profile"));
    CHECK(!CALL(RegOpenKeyExA,parent,w_string("profile"),0,3,p+4));
    key=rd32(p+4);
    CHECK(!CALL(RegCloseKey,parent));
    wr32(p,2);
    CHECK(CALL(RegQueryValueExW,key,wide(L"language"),0,0,p+8,p)==234 && rd32(p)==12);
    wr32(p+4,32);
    CHECK(!CALL(RegEnumValueW,key,0,p+64,p+4,0,0,p+8,p) && rd32(p+4)==8);
    CHECK(!wcscmp(w_utf16(p+64),L"Language") && !wcscmp(w_utf16(p+8),L"en_US"));
    wr32(p+4,32);
    CHECK(!CALL(RegEnumValueA,key,0,p+64,p+4,0,0,p+8,p) && !strcmp(w_str(p+8),"en_US"));
    return key;
}

static u32 desktop(u32 p)
{
    CHECK(rd32(0x10201c) && rd32(0x102380+108)==CALL(GetSystemMetrics,0));
    u32 h=CALL(CreateWindowExA,0,0x80,0,0,0,0,320,200,0,0,0,0);
    CHECK(h && !CALL(ShowWindow,h,2) && CALL(IsIconic,h));
    CHECK(CALL(ShowWindow,h,9) && !CALL(IsIconic,h));
    CHECK(CALL(SetWindowPos,h,0,20,30,640,480,0x40) && CALL(IsWindowVisible,h));
    CHECK(!CALL(SetWindowLongW,h,(u32)-21,55) && CALL(GetWindowLongA,h,(u32)-21)==55);
    CHECK(CALL(SetWindowLongA,h,(u32)-21,77)==55 && CALL(GetWindowLongW,h,(u32)-21)==77);
    wr32(p,4); wr32(p+4,5);
    CHECK(CALL(ClientToScreen,h,p) && rd32(p)==24 && rd32(p+4)==35);
    CHECK(CALL(ScreenToClient,h,p) && rd32(p)==4 && rd32(p+4)==5);
    CHECK(CALL(SystemParametersInfoA,0x70,0,p,0) && rd32(p)==10);
    CHECK(CALL(SystemParametersInfoW,0x70,0,p,0) && rd32(p)==10);
    CHECK(CALL(SetPropA,h,w_string("state"),19) && CALL(GetPropW,h,wide(L"STATE"))==19);
    CHECK(CALL(RemovePropW,h,wide(L"state"))==19 && !CALL(GetPropA,h,w_string("state")));
    wr16(p+68,220);
    CHECK(CALL(EnumDisplaySettingsW,0,9,p) && rd32(p+172)==1280);
    CHECK(!CALL(ChangeDisplaySettingsW,p,2) && CALL(GetSystemMetrics,0)!=1280);
    CHECK(!CALL(ChangeDisplaySettingsW,p,0) && CALL(GetSystemMetrics,0)==1280);
    wr32(p,104);
    CHECK(CALL(GetMonitorInfoW,CALL(MonitorFromWindow,h,1),p) && rd32(p+12)==1280);
    CHECK(CALL(SystemParametersInfoA,48,0,p,0) && rd32(p+8)==1280);
    return h;
}

static void diagnostics(u32 p)
{
    u32 dll=wide(L"" GUEST_ROOT "Windows\\System32\\kernel32.dll");
    u32 ansi=w_string("kernel32.dll");
    u32 n=CALL(GetFileVersionInfoSizeA,ansi,0),buf=w_alloc(n);
    CHECK(n>92 && !CALL(GetFileVersionInfoA,ansi,0,n-1,buf) && CALL(GetLastError,0)==122);
    CHECK(CALL(GetFileVersionInfoA,ansi,0,n,buf) && CALL(VerQueryValueW,buf,wide(L"\\"),p,p+4));
    CHECK(CALL(GetFileVersionInfoSizeW,dll,0)==n && CALL(GetFileVersionInfoW,dll,0,n,buf));
    CHECK(CALL(VerQueryValueA,buf,w_string("\\"),p,p+4) && rd32(p+4)==52);
    CHECK(rd32(rd32(p)+8)==0x50001 && rd32(rd32(p)+12)==2600u<<16);
    CHECK(CALL(VerQueryValueA,buf,w_string("\\StringFileInfo\\040904B0\\FileVersion"),p,p+4));
    CHECK(!strcmp(w_str(rd32(p)),"5.1.2600.0"));
    CHECK(w_export(w_module("dbghelp"),"SymInitialize")==(0x90000000u|A_SymInitialize));
    CHECK(CALL(SymInitialize,UINT32_MAX,0,1) && CALL(SymGetModuleBase,UINT32_MAX,0x101000)==0x100000);
    CHECK(!CALL(MiniDumpWriteDump,UINT32_MAX,1,0,0,0,0,0) && CALL(GetLastError,0)==50);
    CHECK(CALL(SymCleanup,UINT32_MAX));
}

#ifdef W32_TEST_NET
void xb_fn_00101010(XbCpu *c)
{
    if (rd32(c->esp+8)==0x110) {
        u32 hwnd=rd32(c->esp+4);
        CHECK(CALL(GetDlgItem,hwnd,10));
        fprintf(stderr,"modeless init %u\n",rd32(c->esp+16));
        CHECK(CALL(EndDialog,hwnd,0));
    }
    w_abi(c,1,4);
}

static void startup(u32 p)
{
    CHECK(rd32(0x102020)>92 && rd32(0x102020)<=4096 && rd32(0x102024));
    CHECK(rd32(0x102028) && rd32(0x10202c) && rd32(0x102810)==w_module("version"));
    CHECK(rd32(rd32(0x102800))==0x04e4040c && rd32(0x102804)==4);
    u32 buf=0x103000,ansi=rd32(0x102808);
    CHECK(!strcmp(w_str(ansi),"7.2.3.4") && rd32(0x10280c)==8);
    CHECK(CALL(VerQueryValueW,buf,wide(L"\\VarFileInfo\\Translation"),p,p+4) && rd32(p)==rd32(0x102800));
    CHECK(CALL(VerQueryValueW,buf,wide(L"\\StringFileInfo\\040C04E4\\ProductName"),p,p+4));
    u32 title=rd32(p);
    CHECK(!wcscmp(w_utf16(title),L"Caf\x00e9") && rd32(p+4)==5);
    CHECK(CALL(VerQueryValueA,buf,w_string("\\StringFileInfo\\040C04E4\\ProductName"),p,p+4));
    CHECK(!strcmp(w_str(rd32(p)),"Caf\xe9") && rd32(p+4)==5 && rd16(title+6)==0xe9);
    CHECK(!strcmp(w_str(ansi),"7.2.3.4") && ansi>buf && ansi+8<=buf+rd32(0x102020));
    CHECK(!CALL(VerQueryValueA,buf,w_string("\\StringFileInfo\\040904B0\\FileVersion"),p,p+4));
    u32 len=rd16(buf+92);
    wr16(buf+92,0xffff);
    CHECK(!CALL(VerQueryValueA,buf,0x102680,p,p+4) && CALL(GetLastError,0)==1813);
    wr16(buf+92,len);
    CHECK(rd32(0x102030)==1 && rd32(0x102034)==2);
    CHECK(CALL(DialogBoxParamW,0x100000,1,0,0,0)==2);
    CHECK(CALL(DialogBoxIndirectParamA,0x100000,0x104100,0,0,0)==2);
    CHECK(!CALL(CreateDialogParamW,0x100000,2,0,0,0) && CALL(GetLastError,0)==13);
    CHECK(!CALL(CreateDialogParamA,0x100000,2,0,0,0) && CALL(GetLastError,0)==13);
    CHECK(CALL(MessageBoxW,0,wide(L"Skip \x2603"),wide(L"Video"),4)==7);
    wr32(p,40); wr32(p+20,wide(L"Options"));
    CHECK(!CALL(PropertySheetW,p));
    CHECK(CALL(ShellExecuteA,0,0,w_string("help.exe"),0,0,1)==5 && CALL(GetLastError,0)==5);
    CHECK(!CALL(CreateProcessA,w_string("setup.exe"),0,0,0,0,0,0,0,0,0) && CALL(GetLastError,0)==2);
    CHECK(!CALL(OpenSCManagerA,0,0,1) && CALL(GetLastError,0)==5);
    CHECK(!CALL(OpenServiceW,0,wide(L"driver"),1) && CALL(GetLastError,0)==5);
    u32 pipe=w_string("\\\\.\\pipe\\startup");
    CHECK(CALL(CreateNamedPipeA,pipe,0,0,1,0,0,0,0)==UINT32_MAX && CALL(GetLastError,0)==5);
    CHECK(CALL(CreateFileA,pipe,0,0,0,3,0,0)==UINT32_MAX && CALL(GetLastError,0)==2);
    CHECK(!CALL(ConnectNamedPipe,UINT32_MAX,0) && CALL(GetLastError,0)==6);
    CHECK(!CALL(SymGetModuleBase,1,0) && CALL(GetLastError,0)==6);
    CHECK(!CALL(LoadLibraryA,w_string("wmvcore.dll")) && CALL(GetLastError,0)==126);
    CHECK(!CALL(LoadLibraryA,w_string("quartz.dll")) && CALL(GetLastError,0)==126);
    const u32 graph[]={0xe436ebb3,0x11ce524f,0x2000539f,0x70a70baf};
    memcpy(w_ptr(p,16,1),graph,16);
    CHECK(!CALL(CoInitialize,0));
    const u32 iid[]={0x56a868a9,0x11ce0ad4,0x20003ab0,0x70a70baf};
    memcpy(w_ptr(p+32,16,1),iid,16);
    CHECK(CALL(CoCreateInstance,p,0,1,p+32,p+16)==0x80040154 && !rd32(p+16));
    CALL(CoUninitialize,0);
}

static u32 offline(u32 p)
{
    CHECK(!rd32(0x102038) && rd16(0x102900)==0x202 && !rd32(0x10203c));
    u32 s=CALL(socket,2,2,17);
    CHECK(s!=UINT32_MAX);
    wr32(p,1);
    CHECK(!CALL(ioctlsocket,s,0x8004667e,p));
    wr32(p,2); wr32(p+4,0x010200c0);
    CHECK(CALL(connect,s,p,16)==UINT32_MAX && CALL(WSAGetLastError,0)==10051);
    CHECK(CALL(sendto,s,p,1,0,p,16)==UINT32_MAX && CALL(WSAGetLastError,0)==10051);
    wr32(p+4,0x0100007f);
    CHECK(CALL(connect,s,p,16)==UINT32_MAX && CALL(WSAGetLastError,0)==10061);
    wr32(p,1); wr32(p+4,s);
    CHECK(!CALL(select,0,p,0,0,0) && !rd32(p));
    return s;
}

typedef struct { u32 file,map,held,first,second,hash; } Stream;

static Stream open_archive(u32 p)
{
    Stream s={0};
    s.file=CALL(CreateFileA,w_string("sliding.big"),0x80000000,0,0,3,0,0);
    CHECK(s.file!=UINT32_MAX && CALL(GetFileSizeEx,s.file,p) && rd32(p)==0x500004 && rd32(p+4)==1);
    CHECK(!CALL(DeviceIoControl,s.file,0,0,0,0,0,p,0) && !rd32(p) && CALL(GetLastError,0)==1);
    s.map=CALL(CreateFileMappingA,s.file,0,0x08000002,0,0,0);
    CHECK(s.map && !CALL(MapViewOfFile,s.map,4,0,0,0) && CALL(GetLastError,0)==8);
    CHECK(!CALL(MapViewOfFile,s.map,4,1,1,4) && CALL(GetLastError,0)==1132);
    wr32(p,0);
    CHECK(CALL(SetFilePointer,s.file,UINT32_MAX,p,0)==UINT32_MAX && !CALL(GetLastError,0));
    CHECK(CALL(SetFilePointer,s.file,1,p,1)==0 && rd32(p)==1);
    CHECK(CALL(SetFilePointerEx,s.file,0,0,p,1) && !rd32(p) && rd32(p+4)==1);
    CHECK(CALL(SetFilePointerEx,s.file,0xfffffffc,UINT32_MAX,0,2));
    return s;
}

static void stream_frame(Stream *s,u32 frame,u32 sock,u32 p)
{
    CHECK(CALL(ReadFile,s->file,p,4,p+4,0) && rd32(p+4)==4 && rd32(p)==0x123400a0);
    CHECK(CALL(SetFilePointerEx,s->file,0x500000,1,p,0) && rd32(p)==0x500000 && rd32(p+4)==1);
    for (u32 i=40*(frame-1);i<40*frame;++i) {
        u64 offset=0xffb00000ull+((u64)i<<16);
        u32 v=CALL(MapViewOfFile,s->map,4,(u32)(offset>>32),(u32)offset,65540);
        CHECK(v && !(v&65535) && !w_span(v,4,1));
        if (i==0) s->first=v;
        if (i==1) s->second=v;
        CHECK(v==((i&1) ? s->second : s->first));
        CHECK(rd32(v)==0x12340000+i && rd32(v+65536)==0x12340001+i && !rd32(v+4));
        if (s->held) {
            CHECK(rd32(s->held+65536)==rd32(v));
            CHECK(CALL(UnmapViewOfFile,s->held) && !w_span(s->held,1,0));
        }
        s->held=v;
        s->hash=s->hash*31+rd32(v);
    }
    CHECK(CALL(SetFilePointerEx,s->file,0,0,p,1) && rd32(p)==0x500000 && rd32(p+4)==1);
    CHECK(CALL(recvfrom,sock,p,4,0,0,0)==UINT32_MAX && CALL(WSAGetLastError,0)==10035);
}
#endif

void xb_fn_00101000(XbCpu *c)
{
    u32 result=w_callback(0x101040,NULL,0,0);
#ifdef W32_TEST_NET
    CHECK(result==11001);
#else
    CHECK(result==1);
#endif
    u32 p=w_alloc(1024);
    hardware(p); files(p); diagnostics(p);
    u32 key=registry(p),h=desktop(p),name=w_string("Frame");
    u32 m=CALL(CreateFileMappingA,UINT32_MAX,0,4,0,4096,w_string("shared"));
    CHECK(m && CALL(OpenFileMappingW,2,0,wide(L"shared"))==m && CALL(CloseHandle,m));
    u32 view=CALL(MapViewOfFile,m,2,0,0,0);
    CHECK(view && CALL(CloseHandle,m));
#ifdef W32_TEST_NET
    startup(p);
    u32 sock=offline(p);
    Stream stream=open_archive(p);
#endif
    for (u32 i=1;i<=4;++i) {
        if (i>1) {
            wr32(p,4);
            CHECK(!CALL(RegQueryValueExA,key,name,0,0,p+4,p));
            CHECK(rd32(p+4)==i-1 && CALL(GetPropA,h,name)==i-1 && rd32(view)==i-1);
            CHECK(CALL(GetEnvironmentVariableA,w_string("mode"),p,8)==4 && !strcmp(w_str(p),"test"));
            CHECK(CALL(GetSystemMetrics,0)==1280);
        }
        wr32(view,i);
        CHECK(!CALL(RegSetValueExA,key,name,0,4,view,4) && CALL(SetPropA,h,name,i));
        u32 pixels[16]={rd32(view),CALL(GetPropA,h,name),CALL(GetSystemMetrics,0)};
#ifdef W32_TEST_NET
        stream_frame(&stream,i,sock,p);
        pixels[3]=stream.hash; pixels[4]=rd32(stream.held); pixels[5]=CALL(WSAGetLastError,0);
#endif
        w_present_dib(0,4,4,(const u8 *)pixels,NULL);
        w_park();
    }
#ifdef W32_TEST_NET
    CHECK(CALL(UnmapViewOfFile,stream.held) && CALL(CloseHandle,stream.map) && CALL(CloseHandle,stream.file));
    CHECK(CALL(VirtualQuery,stream.first,p,28)==28 && rd32(p+16)==0x10000 && rd32(p+12)>=4*65536);
    CHECK(!CALL(closesocket,sock) && !CALL(WSACleanup,0));
    fprintf(stderr,"160 windows recycled\n");
#endif
    CHECK(CALL(UnmapViewOfFile,view) && !CALL(RegCloseKey,key));
    CHECK(CALL(RemovePropA,h,name)==4 && CALL(DestroyWindow,h));
    CHECK(!CALL(ChangeDisplaySettingsA,0,0));
    w_abi(c,0,0);
}
