/* Synthetic two-process save test through the PE32 dispatcher. */
#include <windows.h>
#include "w32_fixture.h"
#include "w32_calls.h"
#include "w32_history.h"
#include "w32_loader.h"
#include "base.h"

static u32 wide(const wchar_t *value)
{
    u32 n=2*((u32)wcslen(value)+1),p=w_alloc(n);
    memcpy(w_ptr(p,n,1),value,n);
    return p;
}

static void folders(u32 p,int second)
{
    u32 bw=w_string("Black & White 2\\Profiles"),fable=wide(L"My Games\\Fable\\Saves");
    u32 folder=w_string(GUEST_ROOT "Documents\\Black & White 2\\Profiles");
    CHECK((CALL(GetFileAttributesA,folder)!=UINT32_MAX)==second);
    CHECK(CALL(GetFileAttributesExA,folder,0,p)==(u32)second);
    if (second) CHECK(rd32(p)&FILE_ATTRIBUTE_DIRECTORY);
    CHECK(!CALL(SHGetFolderPathAndSubDirA,0,0x8005,0,0,bw,p));
    CHECK(!strcmp(w_str(p),GUEST_ROOT "Documents\\Black & White 2\\Profiles"));
    CHECK(!CALL(SHGetFolderPathAndSubDirW,0,5,0,0,fable,p));
    CHECK(!wcscmp(w_utf16(p),L"" GUEST_ROOT "Documents\\My Games\\Fable\\Saves"));
    CHECK(CALL(SHGetFolderPathAndSubDirA,0,5,0,0,w_string("..\\outside"),p));
    CHECK(CALL(SHGetSpecialFolderPathA,0,p,26,1) && !strcmp(w_str(p),GUEST_ROOT "AppData"));
    CHECK(CALL(SHGetSpecialFolderPathW,0,p,28,1) && !wcscmp(w_utf16(p),L"" GUEST_ROOT "LocalAppData"));
    CHECK(!CALL(SHGetFolderPathA,0,35,0,0,p) && !strcmp(w_str(p),GUEST_ROOT "ProgramData"));
    CHECK(!CALL(SHGetFolderPathW,0,5,0,0,p) && !wcscmp(w_utf16(p),L"" GUEST_ROOT "Documents"));
    CHECK(CALL(CreateDirectoryA,w_string(GUEST_ROOT "AppData\\Microsoft Games\\Halo"),0)==(u32)!second);
    CHECK(CALL(CreateDirectoryW,wide(L"" GUEST_ROOT "LocalAppData\\Black & White\\Player"),0)==(u32)!second);
    if (second) CHECK(CALL(GetLastError,0)==183);
    CHECK(!CALL(CreateDirectoryA,w_string(GUEST_ROOT "link\\escape"),0));
    CHECK(CALL(CreateFileA,w_string(GUEST_ROOT "alias"),GENERIC_WRITE,0,0,CREATE_ALWAYS,0,0)==UINT32_MAX);
    CHECK(!CALL(WritePrivateProfileStringA,bw,bw,bw,w_string(GUEST_ROOT "link\\win.ini")));
}

static void files(u32 p,int second)
{
    u32 name=wide(L"" GUEST_ROOT "Documents\\My Games\\Fable\\Saves\\01.sav");
    u32 slot=w_string(GUEST_ROOT "Documents\\Black & White 2\\Profiles\\Player\\profile.dat");
    u32 ini=w_string(GUEST_ROOT "ProgramData\\win.ini"),sec=w_string("Game"),key=w_string("Width");
    u32 win=wide(L"" GUEST_ROOT "ProgramData\\win.ini"),game=wide(L"Game"),user=wide(L"Player");
    if (!second) {
        CHECK(CALL(WriteProfileStringA,sec,key,w_string("1024")));
        CHECK(CALL(WritePrivateProfileStringA,sec,key,w_string("800"),ini));
        CHECK(CALL(WritePrivateProfileStringW,game,user,wide(L"Ren\u00e9"),win));
        CHECK(CALL(WritePrivateProfileStringW,game,wide(L"Width"),wide(L"1440"),win));
        CHECK(CALL(WritePrivateProfileStringA,sec,w_string("Old"),0,ini));
    }
    CHECK(CALL(GetProfileStringA,sec,key,0,p,32)==4 && !strcmp(w_str(p),"1024"));
    CHECK(CALL(GetProfileIntA,sec,key,0)==1024);
    CHECK(CALL(GetPrivateProfileIntA,sec,key,0,ini)==1440);
    CHECK(CALL(GetPrivateProfileIntW,game,wide(L"width"),0,win)==1440);
    CHECK(CALL(GetPrivateProfileStringW,game,user,0,p,32,win)==4 && !wcscmp(w_utf16(p),L"Ren\u00e9"));
    CHECK(CALL(GetPrivateProfileStringA,sec,w_string("Old"),w_string("gone"),p,32,ini)==4);
    CHECK(!strcmp(w_str(p),"gone"));
    for (u32 i=0;i<2;++i) {
        u32 access=second ? GENERIC_READ : GENERIC_WRITE,mode=second ? OPEN_EXISTING : CREATE_NEW;
        u32 h=i ? CALL(CreateFileW,name,access,0,0,mode,0,0) : CALL(CreateFileA,slot,access,0,0,mode,0,0);
        CHECK(h!=UINT32_MAX);
        if (second) CHECK(CALL(ReadFile,h,p,4,p+8,0) && rd32(p)==100+i);
        else {
            wr32(p,100+i);
            CHECK(CALL(WriteFile,h,p,4,p+8,0));
        }
        CHECK(rd32(p+8)==4 && CALL(CloseHandle,h));
    }
}

static u32 registry(u32 p,int second)
{
    u32 screen=w_string("Software\\Lionhead Studios Ltd\\Black & White\\BWSetup");
    for (u32 i=1;i<=2;++i) {
        CHECK(!CALL(RegOpenKeyExA,0x80000000u+i,screen,0,3,p));
        u32 h=rd32(p),name=w_string("ScreenW");
        wr32(p+4,4);
        CHECK(!CALL(RegQueryValueExA,h,name,0,0,p+8,p+4));
        CHECK(rd32(p+8)==(second ? 1440+i : 800));
        if (!second) {
            wr32(p+8,1440+i);
            CHECK(!CALL(RegSetValueExA,h,name,0,4,p+8,4));
        }
        CHECK(!CALL(RegCloseKey,h));
    }
    u32 halo=wide(L"Software\\Microsoft\\Microsoft Games\\Halo");
    CHECK(!CALL(RegCreateKeyExW,0x80000002,halo,0,0,0,3,0,p,p+4));
    CHECK(rd32(p+4)==(second ? 2u : 1u));
    u32 h=rd32(p);
    if (!second) CHECK(!CALL(RegSetValueExW,h,wide(L"Name"),0,REG_SZ,wide(L"Pilot"),12));
    wr32(p+4,32);
    CHECK(!CALL(RegQueryValueExA,h,w_string("name"),0,0,p+8,p+4) && !strcmp(w_str(p+8),"Pilot"));
    CHECK(!CALL(RegCloseKey,h));
    CHECK(!CALL(RegCreateKeyExA,0x80000001,w_string("Software\\Lionhead Studios Ltd\\Black & White 2"),
                0,0,0,3,0,p,p+4));
    CHECK(rd32(p+4)==(second ? 2u : 1u));
    return rd32(p);
}

void xb_fn_00101000(XbCpu *c)
{
    /* Observer outside the guest snapshot. Stop launch one immediately
     * after F6 commits so no later SetValue can mask a stale disk hive. */
    static int reached_end;
    int second=host_arg("--launch")[0]=='2';
    u32 p=w_alloc(1024);
    folders(p,second);
    files(p,second);
    u32 h=registry(p,second),name=w_string("Frame");
    for (u32 i=1;i<=4;++i) {
        wr32(p,4);
        u32 err=CALL(RegQueryValueExA,h,name,0,0,p+4,p);
        if (i==1 && !second) CHECK(err==2);
        else CHECK(!err && rd32(p+4)==(i==1 ? 2 : i-1));
        wr32(p+4,i);
        CHECK(!CALL(RegSetValueExA,h,name,0,REG_DWORD,p+4,4));
        u32 pixels[]={i,2,3,4};
        w_present_dib(p,2,2,(const u8 *)pixels,NULL);
        if (i==4) reached_end=1;
        w_park();
        if (!second && reached_end && i==2) break;
    }
    CHECK(!CALL(RegCloseKey,h));
    w_abi(c,0,0);
}
