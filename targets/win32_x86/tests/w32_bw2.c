/* Synthetic module only. Exercise DllMain before first diagnostic call. */
#include "w32_fixture.h"
#include "w32_calls.h"
#include "w32_threads.h"
#include "w32_loader.h"
#include <d3d9.h>

void bindings0(void); void bindings1(void); void bindings2(void);
static u32 attached,initialized,devices;
void boot_rewind(u32 block);
extern const char *const script_names[];

/* A synthetic cdecl Process reads the writable data export. */
void xb_fn_100010b0(XbCpu *c)
{
    w_abi(c,rd32(0x10002000),0);
}

static void check_scripts(u32 module)
{
    for (u32 i=1;i<=58;++i) {
        u32 expected=module+(i==10 ? 0x2000 : 0x1010+4*i);
        CHECK(CALL(GetProcAddress,module,i)==expected);
        CHECK(CALL(GetProcAddress,module,w_string(script_names[i-1]))==expected);
    }
    CHECK(!CALL(GetProcAddress,module,59) && !CALL(GetProcAddress,module,w_string("process")));
    wr32(CALL(GetProcAddress,module,10),0xcafe);
}

static u32 guid(const u32 *fields)
{
    u32 p=w_alloc(16);
    memcpy(w_ptr(p,16,1),fields,16); return p;
}

void xb_fn_02801000(XbCpu *c)
{
    if (rd32(c->esp+8)==1) {
        CHECK(!attached && rd32(c->esp+4)==0x2800000);
        CHECK(rd16(rd32(rd32(c->fs_base+44)))==0x6261);
        ++attached;
    }
    w_abi(c,1,3);
}

void xb_fn_02801010(XbCpu *c)
{
    CHECK(attached==1 && rd32(c->esp+4)==UINT32_MAX && !rd32(c->esp+8));
    ++initialized;
    w_abi(c,1,3);
}

void xb_fn_00101010(XbCpu *c)
{
    u32 desc=rd32(c->esp+4);
    CHECK(rd32(c->esp+8)==0x1234 && !rd32(desc+4) && rd32(desc+8)==0xdef00000);
    CHECK(!strcmp(w_str(rd32(desc+24)),"Virtual Speakers"));
    ++devices;
    w_abi(c,1,2);
}

void xb_fn_00101020(XbCpu *c)
{
    u32 p=rd32(c->esp+16);
    CHECK(!rd32(c->esp+4) && *w_str(rd32(c->esp+8)) && *w_str(rd32(c->esp+12)));
    CHECK(p && !CALL(DirectDrawCreateEx,0,p+4,rd32(p),0));
    u32 dd=rd32(p+4);
    CHECK(!METHOD(dd,23,p+8,p+24,0) && rd32(p+24)==256u<<20);
    CHECK(!ZERO(dd,2));
    wr32(p+28,1);
    w_abi(c,1,4);
}

static void probes(u32 p)
{
    u32 cls=guid(ARGS(0xd7b70ee0,0x11cf4340,0x200063b0,0x35cdc2af));
    u32 dd7=guid(ARGS(0x15e65ec0,0x11d23b9c,0x60002fb9,0x5bea9797));
    CHECK(!CALL(CoInitialize,0) && !CALL(CoCreateInstance,cls,0,1,dd7,p));
    u32 dd=rd32(p);
    CHECK(METHOD(dd,23,p,p+16,p+20)==0x800401f0u);
    CHECK(!METHOD(dd,18,0) && METHOD(dd,18,0)!=0);
    wr32(p,0x10000000);
    CHECK(!METHOD(dd,23,p,p+16,p+20) && rd32(p+16)==256u<<20 && rd32(p+20)==rd32(p+16));
    CHECK(METHOD(dd,23,p,0,0)!=0);
    wr32(p,380);
    CHECK(!METHOD(dd,11,p,0) && rd32(p+60)==256u<<20 && rd32(p+64)==rd32(p+60));
    wr32(p,dd7); wr32(p+8,0x10000000); wr32(p+28,0);
    CHECK(!CALL(DirectDrawEnumerateA,0x101020,p) && rd32(p+28)==1);
    CHECK(!ZERO(dd,2));
    cls=guid(ARGS(0x47d4d946,0x11cf62e8,0x4544bc93,0x5453));
    u32 dsid=guid(ARGS(0x279afa83,0x11ce4981,0x200021a5,0x60e50baf));
    CHECK(!CALL(CoCreateInstance,cls,0,1,dsid,p));
    u32 ds=rd32(p);
    CHECK(METHOD(ds,6,1,2)==0x887800aau);
    CHECK(!METHOD(ds,10,0) && !METHOD(ds,6,1,2) && METHOD(ds,10,0)==0x88780082u);
    CHECK(!ZERO(ds,2));
    cls=guid(ARGS(0x11ab3ec0,0x11d125ec,0xc000d8a4,0xca8ac24f));
    u32 factory=guid(ARGS(1,0,0xc0,0x46000000));
    u32 iid=guid(ARGS(0x31efac30,0x11d0515c,0xaa00aaa9,0x93be6100));
    u32 prop=guid(ARGS(0x84624f82,0x11d125ec,0xc000d8a4,0xca8ac24f));
    u32 module=CALL(LoadLibraryA,w_string("dsound.dll"));
    u32 get=CALL(GetProcAddress,module,w_string("DllGetClassObject"));
    CHECK(module && get && !invoke(get,ARGS(cls,factory,p),3,0) && rd32(p));
    u32 obj=rd32(p);
    CHECK(!METHOD(obj,3,0,iid,p));
    u32 ks=rd32(p);
    CHECK(ks && !METHOD(ks,5,prop,7,p+8) && rd32(p+8)==1);
    CHECK(METHOD(ks,3,prop,7,0,0,UINT32_MAX,8,p+8)!=0 && !devices);
    wr32(p,0x102000);
    CHECK(METHOD(ks,3,prop,7,0,0,p,8,p+8)!=0 && !devices);
    wr32(p,0x101010); wr32(p+4,0x1234);
    CHECK(METHOD(ks,3,prop,7,0,0,p,7,p+8)!=0 && !devices);
    CHECK(!METHOD(ks,3,prop,7,0,0,p,8,p+8) && devices==1 && rd32(p+8)==8);
    CHECK(!ZERO(ks,2) && !ZERO(obj,2));
    CALL(CoUninitialize,0);
    CHECK(!CALL(LoadLibraryA,w_string("openal32.dll")));
    memset(w_ptr(p,64,1),0,64);
    wr8(p,0x33);
    CHECK(CALL(Netbios,p)==3 && rd8(p+1)==3 && rd8(p+49)==3);
    wr8(p,0x32);
    CHECK(!CALL(Netbios,p) && !rd8(p+49));
    wr8(p,0x33); memset(w_ptr(p+10,16,1),' ',16); wr8(p+10,'*'); wr32(p+4,p+64);
    wr16(p+8,59);
    CHECK(CALL(Netbios,p)==1 && rd8(p+1)==1 && rd8(p+49)==1);
    wr16(p+8,0x258);
    CHECK(!CALL(Netbios,p) && rd16(p+8)==60 && rd8(p+64)==2);
    wr8(p+48,1);
    CHECK(CALL(Netbios,p)==0x23 && rd8(p+1)==rd8(p+49));
}

static void profile(u32 p)
{
    u32 key=w_string("Software\\Electronic Arts\\Black and White 2");
    CHECK(CALL(RegOpenKeyExA,0x80000001,key,0,1,p)==2);
    CHECK(!CALL(RegOpenKeyExA,0x80000002,key,0,1,p));
    wr32(p+4,32);
    CHECK(!CALL(RegQueryValueExA,rd32(p),w_string("Locale"),0,0,p+8,p+4));
    CHECK(!strcmp(w_str(p+8),"en_US"));
    CHECK(CALL(RegQueryValueExA,rd32(p),w_string("MiniDumpType"),0,0,p+8,p+4)==2);
    CHECK(!CALL(RegCloseKey,rd32(p)));
    CHECK(w_export(w_module("shell32"),"SHGetFolderPathA"));
    CHECK(!CALL(SHGetFolderPathA,0,5,0,0,p) && !strcmp(w_str(p),GUEST_ROOT "Documents"));
    u32 path=w_string(GUEST_ROOT "Documents\\Black & White 2\\Profiles\\Player");
    CHECK(!CALL(SHCreateDirectoryExA,0,path,0));
    CHECK(CALL(SHCreateDirectoryExA,0,path,0)==183);
    path=w_string(GUEST_ROOT "Documents\\Black & White 2\\Profiles\\Player\\Profile.ini");
    u32 file=CALL(CreateFileA,path,0x40000000,0,0,2,0,0);
    CHECK(file!=UINT32_MAX && CALL(WriteFile,file,w_string("test"),4,p,0) && rd32(p)==4);
    CHECK(CALL(CloseHandle,file));
}

/* BW2 unmasks invalid, divide, overflow and underflow. Ordinary finite
 * transcendentals must still work with the oracle's exception handling. */
static void check_x87(void)
{
    XbCpu cpu={0};
    xb_fninit(&cpu);
    xb_fldcw(&cpu,0x222);
    CHECK(cpu.fcw==0x262);
    xb_fild(&cpu,0);
    xb_ftrans(&cpu,0xfb); /* FSINCOS */
    CHECK(xb_fst32(&cpu)==0x3f800000);
    xb_fpop(&cpu);
    CHECK(xb_fst32(&cpu)==0 && !(cpu.fsw&XF_PENDING));
}

void xb_fn_00101000(XbCpu *c)
{
    check_x87();
    bindings0(); bindings1(); bindings2();
    CHECK(!rd32(0x1050a0) && attached==1 && !initialized);
    u32 block=rd32(rd32(c->fs_base+0x2c)),other=rd32(rd32(threads[16].teb+0x2c));
    CHECK(block && other && block!=other && rd32(block)==0x6261 && !rd32(block+4));
    wr32(block+4,123);
    CHECK(!rd32(other+4) && CALL(TlsAlloc,0)==0 && CALL(TlsSetValue,0,99) && rd32(block+4)==123);
    CHECK(invoke(0x105004,ARGS(UINT32_MAX,0,1),3,1) && initialized==1);
    u32 p=w_alloc(1024);
    CHECK(CALL(ReadProcessMemory,UINT32_MAX,block,p,8,p+8) && rd32(p+4)==123 && rd32(p+8)==8);
    CHECK(!CALL(ReadProcessMemory,123,block,p,8,0) && CALL(GetLastError,0)==6);
    CHECK(!CALL(ReadProcessMemory,UINT32_MAX,0,p,8,0) && CALL(GetLastError,0)==299);
    CHECK(CALL(GetProcessAffinityMask,UINT32_MAX,p,p+4) && rd32(p)==1 && rd32(p+4)==1);
    CALL(GetSystemInfo,p);
    CHECK(rd32(p+16)==1 && rd32(p+20)==1);
    wr32(p,64);
    CHECK(CALL(GlobalMemoryStatusEx,p) && rd32(p+8)==1024u<<20 && !rd32(p+12));
    CHECK(rd32(p+16)==768u<<20 && !rd32(p+20));
    wr32(p,block); wr32(p+4,8);
    u32 ntdll=CALL(LoadLibraryA,w_string("ntdll"));
    CHECK(ntdll && CALL(GetProcAddress,ntdll,w_string("ZwLockVirtualMemory")));
    CHECK(CALL(GetProcAddress,ntdll,w_string("ZwUnlockVirtualMemory")));
    CHECK(!CALL(ZwLockVirtualMemory,UINT32_MAX,p,p+4,1));
    CHECK(!CALL(ZwUnlockVirtualMemory,UINT32_MAX,p,p+4,1));
    CHECK(CALL(ZwLockVirtualMemory,UINT32_MAX,UINT32_MAX,p+4,1)==0xc000000du);
    CHECK(CALL(ZwUnlockVirtualMemory,123,p,p+4,1)==0xc000000du);
    u32 crt=w_module("msvcrt");
    CHECK(rd32(w_export(crt,"_winmajor"))==5 && rd32(w_export(crt,"_winminor"))==1 &&
          rd32(w_export(crt,"_osver"))==2600);
    u32 a[]={32};
    u32 mem=w_callback(w_export(crt,"??2@YAPAXI@Z"),a,1,1);
    CHECK(mem && w_span(mem,32,1));
    w_callback(w_export(crt,"??3@YAXPAX@Z"),&mem,1,1);
    u32 name=w_string("Global\\BlackAndWhite2IsAlreadyLoaded");
    CHECK(!CALL(OpenMutexA,0,0,name));
    u32 mutex=CALL(CreateMutexA,0,0,name);
    CHECK(mutex && CALL(OpenMutexA,0,0,name)==mutex);
    CHECK(CALL(CloseHandle,mutex) && CALL(CloseHandle,mutex));
    probes(p); profile(p);
    u32 api=CALL(Direct3DCreate9,32),id=w_alloc(1100);
    CHECK(api && !METHOD(api,5,0,0,id) && !METHOD(api,14,0,1,p));
    D3DCAPS9 caps;
    memcpy(&caps,w_ptr(p,sizeof caps,0),sizeof caps);
    fprintf(stderr,"adapter=%s vendor=%x vs=%x ps=%x\n",w_str(id+512),rd32(id+1064),
            (u32)caps.VertexShaderVersion,(u32)caps.PixelShaderVersion);
    CHECK(!ZERO(api,2));
    u32 path=w_string(".\\PlugIns\\ScriptLibraryR");
    CHECK(!CALL(GetModuleHandleA,path));
    u32 module=CALL(LoadLibraryA,path);
    CHECK(module==0x10000000 && CALL(GetModuleHandleA,w_string("scriptlibraryr.dll"))==module);
    check_scripts(module);
    boot_rewind(block);
    u32 process=CALL(GetProcAddress,module,w_string("Process"));
    CHECK(process==module+0x10b0 && w_callback(process,NULL,0,1)==0xcafe);
    CHECK(CALL(FreeLibrary,module) && !CALL(GetModuleHandleA,path));
    fprintf(stderr,"BW2 passed\n");
    w_abi(c,0,0);
}
