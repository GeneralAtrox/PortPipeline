/* Synthetic stdcall probes, with an open file, view and search across F6. */
#include <windows.h>
#include "w32_fixture.h"
#include "w32_calls.h"
#include "w32_history.h"
#include "base.h"
#include "w32_loader.h"

static u32 wide(const wchar_t *value)
{
    u32 n=2*((u32)wcslen(value)+1),p=w_alloc(n);
    memcpy(w_ptr(p,n,1),value,n);
    return p;
}

static void drives(u32 p,const char *label)
{
    u32 d=w_string("d:\\"),dw=wide(L"D:\\"),n=label ? 8 : 4;
    CHECK(CALL(GetDriveTypeA,w_string(GUEST_ROOT))==3 && CALL(GetDriveTypeW,wide(L"" GUEST_ROOT))==3);
    CHECK(CALL(GetDriveTypeA,d)==(label ? 5u : 1u) && CALL(GetDriveTypeW,dw)==(label ? 5u : 1u));
    CHECK(CALL(GetLogicalDrives,0)==(label ? 12u : 4u));
    CHECK(CALL(GetLogicalDriveStringsA,0,0)==n+1 && CALL(GetLogicalDriveStringsW,n,p)==n+1);
    CHECK(CALL(GetLogicalDriveStringsA,n+1,p)==n);
    CHECK(!memcmp(w_ptr(p,n+1,0),label ? GUEST_ROOT "\0D:\\\0" : GUEST_ROOT "\0",n+1));
    CHECK(CALL(GetLogicalDriveStringsW,n+1,p)==n);
    CHECK(!memcmp(w_ptr(p,2*n+2,0),label ? L"" GUEST_ROOT "\0D:\\\0" : L"" GUEST_ROOT "\0",2*n+2));
    CHECK(CALL(GetVolumeInformationA,d,p,64,0,0,p+128,p+160,8)==(u32)!!label);
    if (!label) {
        CHECK(CALL(GetLastError,0)==ERROR_INVALID_DRIVE);
        CHECK(CALL(CreateFileA,w_string("D:\\Data\\A.dat"),GENERIC_READ,1,0,3,0,0)==UINT32_MAX);
        CHECK(CALL(FindFirstFileA,w_string("D:\\Data\\*"),p)==UINT32_MAX);
        return;
    }
    CHECK(!strcmp(w_str(p),label) && !strcmp(w_str(p+160),"CDFS") && (rd32(p+128)&FILE_READ_ONLY_VOLUME));
    CHECK(!CALL(GetVolumeInformationW,dw,p,2,0,0,0,0,0) && CALL(GetLastError,0)==122);
    CHECK(CALL(GetVolumeInformationW,dw,p,64,0,0,p+128,p+160,8));
    CHECK(!wcscmp(w_utf16(p+160),L"CDFS") && (rd32(p+128)&FILE_READ_ONLY_VOLUME));
    for (u32 i=0;i<=strlen(label);++i) CHECK(rd16(p+2*i)==(u8)label[i]);
    CHECK(CALL(GetDiskFreeSpaceA,d,p,p+4,p+8,p+12) && !rd32(p+8));
    CHECK(CALL(GetDiskFreeSpaceW,dw,p,p+4,p+8,p+12) && !rd32(p+8));
    CHECK(rd32(p)*rd32(p+4)*rd32(p+12)==700u<<20);
    CHECK(CALL(GetDiskFreeSpaceExA,d,p,p+8,p+16) && !rd32(p) && !rd32(p+16));
    CHECK(CALL(GetDiskFreeSpaceExW,dw,p,p+8,p+16) && rd32(p+8)==700u<<20);
    CHECK(!rd32(p) && !rd32(p+4) && !rd32(p+12) && !rd32(p+16) && !rd32(p+20));
}

static void readonly(u32 p)
{
    u32 a=w_string("D:\\Data\\A.dat"),w=wide(L"D:\\Data\\A.dat"),c=w_string(GUEST_ROOT "A.dat");
    CHECK(CALL(GetFileAttributesA,a)&1 && CALL(GetFileAttributesW,w)&1);
    CHECK(CALL(GetFileAttributesExA,a,0,p) && (rd32(p)&1) && rd32(p+32)==4);
    CHECK(CALL(GetFileAttributesExW,w,0,p) && (rd32(p)&1) && rd32(p+32)==4);
    CHECK(CALL(GetFileAttributesA,w_string("D:\\"))&FILE_ATTRIBUTE_DIRECTORY);
    CHECK(CALL(CreateFileA,a,GENERIC_WRITE,1,0,3,0,0)==UINT32_MAX && CALL(GetLastError,0)==ERROR_WRITE_PROTECT);
    CHECK(CALL(CreateFileW,w,FILE_APPEND_DATA,1,0,3,0,0)==UINT32_MAX && CALL(GetLastError,0)==19);
    CHECK(CALL(CreateFileA,a,GENERIC_READ,1,0,3,FILE_FLAG_DELETE_ON_CLOSE,0)==UINT32_MAX);
    for (u32 i=1;i<=5;++i) if (i!=3)
        CHECK(CALL(CreateFileA,a,GENERIC_READ,1,0,i,0,0)==UINT32_MAX && CALL(GetLastError,0)==19);
    CHECK(!CALL(MoveFileA,a,c) && !CALL(MoveFileA,c,a) && !CALL(DeleteFileW,w));
    CHECK(!CALL(CreateDirectoryA,w_string("D:\\new"),0) && !CALL(RemoveDirectoryA,w_string("D:\\Data")));
    CHECK(!CALL(SetFileAttributesA,a,0) && CALL(GetLastError,0)==19 && !CALL(WritePrivateProfileStringA,a,a,a,a));
    CHECK(!CALL(CopyFileA,c,a,0));
    const char *bad[]={"D:\\..\\outside","D:/Data/../../outside","D:\\link\\outside","D:\\Data\\A.dat:stream",
                       "D:\\Data\\NUL","D:\\\\outside","D:\\Data\\.. \\outside"};
    for (u32 i=0;i<sizeof bad/sizeof *bad;++i) {
        u32 path=w_string(bad[i]);
        CHECK(CALL(CreateFileA,path,GENERIC_READ,1,0,3,0,0)==UINT32_MAX);
        CHECK(CALL(GetFileAttributesA,path)==UINT32_MAX);
    }
    CHECK(!CALL(GetFullPathNameA,w_string(bad[0]),260,p,0));
    CHECK(!CALL(GetFullPathNameA,w_string("D:\\link\\outside"),260,p,0));
    CHECK(CALL(FindFirstFileA,w_string("D:\\link\\*"),p)==UINT32_MAX);
    CHECK(!CALL(SetCurrentDirectoryA,w_string("D:\\link")));
    CHECK(CALL(SetCurrentDirectoryW,wide(L"d:\\Data")) && CALL(GetDriveTypeA,0)==5);
    CHECK(!CALL(SetCurrentDirectoryA,w_string("../..")));
    CHECK(CALL(GetFullPathNameW,wide(L"A.dat"),260,p,p+600)==13 && !wcscmp(w_utf16(p),L"D:\\Data\\A.dat"));
    CHECK(CALL(GetFullPathNameA,w_string("\\Data\\A.dat"),260,p,0)==13 && !strcmp(w_str(p),"D:\\Data\\A.dat"));
    CHECK(CALL(CreateFileA,w_string("A.dat"),GENERIC_WRITE,1,0,3,0,0)==UINT32_MAX);
    u32 file=CALL(CreateFileW,w,GENERIC_READ,1,0,3,0,0);
    CHECK(file!=UINT32_MAX && CALL(CloseHandle,file));
    u32 find=CALL(FindFirstFileW,wide(L"*.dat"),p);
    CHECK(find!=UINT32_MAX && (rd32(p)&1) && CALL(FindClose,find));
}

void xb_fn_00101000(XbCpu *c)
{
    u32 p=w_alloc(1024);
    const char *label=host_arg("--expect");
    drives(p,label);
    if (!label) { w_abi(c,0,0); return; }
    readonly(p);
    u32 find=CALL(FindFirstFileA,w_string("*.dat"),p);
    CHECK(find!=UINT32_MAX && (rd32(p)&1));
    char first=*w_str(p+44);
    CHECK(first=='A' || first=='B');
    u32 file=CALL(CreateFileA,w_string("A.dat"),GENERIC_READ,0,0,OPEN_EXISTING,0,0);
    CHECK(file!=UINT32_MAX && !CALL(WriteFile,file,p,1,p+32,0) && CALL(GetLastError,0)==5);
    CHECK(!CALL(CreateFileMappingA,file,0,PAGE_READWRITE,0,0,0));
    CHECK(!CALL(CreateFileMappingW,file,0,PAGE_WRITECOPY,0,0,0));
    u32 map=CALL(CreateFileMappingA,file,0,PAGE_READONLY,0,0,0);
    CHECK(map && !CALL(MapViewOfFile,map,FILE_MAP_WRITE,0,0,0));
    u32 view=CALL(MapViewOfFile,map,FILE_MAP_READ,0,0,0);
    CHECK(view);
    for (u32 i=0;i<4;++i) {
        CHECK(CALL(ReadFile,file,p,1,p+32,0) && rd32(p+32)==1 && rd8(p)=='a'+i && rd8(view+i)==rd8(p));
        u32 pixels[]={rd8(p),2,3,4};
        w_present_dib(p,2,2,(const u8 *)pixels,NULL);
        w_park();
        CHECK(CALL(GetCurrentDirectoryA,260,p)==7 && !strcmp(w_str(p),"D:\\Data"));
        if (i==1) CHECK(CALL(FindNextFileA,find,p) && *w_str(p+44)!=first);
    }
    CHECK(CALL(FindClose,find) && CALL(UnmapViewOfFile,view) && CALL(CloseHandle,map) && CALL(CloseHandle,file));
    CHECK(CALL(SetCurrentDirectoryA,w_string(GUEST_ROOT)) && CALL(GetDriveTypeA,0)==3);
    file=CALL(CreateFileA,w_string("A.dat"),GENERIC_WRITE,0,0,CREATE_ALWAYS,0,0);
    CHECK(file!=UINT32_MAX && CALL(WriteFile,file,w_string("C"),1,p,0) && CALL(CloseHandle,file));
    w_abi(c,0,0);
}
