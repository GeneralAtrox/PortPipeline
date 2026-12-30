#include "w32_fixture.h"
#include "w32_loader.h"
#include "base.h"
#include "w32_calls.h"

void test_audio(void);
void test_flip(void);

static int fault(const char *name)
{
    const char *value=host_arg("--fault");
    return value && !strcmp(value,name);
}

void xb_fn_00101030(XbCpu *c)
{
    u32 p=rd32(c->esp+4);
    wr32(p+16,c->esp); wr32(p+20,rd32(c->esp));
    wr32(p+24,rd32(c->fs_base)); wr32(p+32,0x56433230);
    w_abi(c,0,0);
}

void xb_fn_00101010(XbCpu *c) { w_abi(c,73,0); }

static void entry(XbCpu *c,u32 base)
{
    CHECK(rd32(c->esp+4)==base && !rd32(c->esp+12));
    u32 reason=rd32(c->esp+8);
    if (reason==1) {
        CHECK(!rd32(base+8192));
        wr32(base+8192,42);
        CHECK(CALL(DisableThreadLibraryCalls,base));
    } else {
        CHECK(!reason && rd32(base+8192)==42);
        wr32(w_base+8192,rd32(w_base+8192)+1);
    }
    w_abi(c,!fault("attach"),3);
}

void xb_fn_10001000(XbCpu *c) { entry(c,0x10000000); }
void xb_fn_11001000(XbCpu *c) { entry(c,0x11000000); }
void xb_fn_11001010(XbCpu *c)
{
    CHECK(rd32(0x11005000)==0x80000002);
    w_abi(c,w_callback(w_base+4112,NULL,0,0),0);
}

void xb_fn_10001010(XbCpu *c)
{
    if (fault("busy")) CHECK(!CALL(FreeLibrary,0x10000000) && CALL(GetLastError,0)==170);
    u32 other=CALL(GetModuleHandleA,w_string("ScriptLibraryR"));
    CHECK(other==0x11000000);
    u32 target=CALL(GetProcAddress,other,1);
    CHECK(target==other+4112);
    w_abi(c,w_callback(target,NULL,0,0),0);
}

void xb_fn_00101070(XbCpu *c)
{
    u32 msg=rd32(c->esp+8);
    if (msg==0x100) wr32(w_base+8200,rd32(c->esp+4));
    w_abi(c,msg==0x81,4);
}

void xb_fn_00101080(XbCpu *c)
{
    u32 record=rd32(c->esp+4),ctx=rd32(c->esp+12);
    CHECK(rd32(record)==0xe1234567 && rd32(record+16)==1 && rd32(record+20)==42);
    CHECK(rd32(ctx+184)==W_END);
    wr32(ctx+176,73);
    w_abi(c,0,4);
}

void test_windows(void)
{
    XbCpu *c=&w_thread->cpu;
    c->esp-=12;
    wr32(c->esp,rd32(c->fs_base)); wr32(c->esp+4,0x101080); wr32(c->esp+8,42);
    wr32(c->fs_base,c->esp);
    CHECK(CALL(RaiseException,0xe1234567,0,1,c->esp+8)==73);
    wr32(c->fs_base,rd32(c->esp)); c->esp+=12;
    u32 p=w_alloc(64),name=w_string("test"),other=w_string("different");
    wr32(p+4,0x101070); wr32(p+36,name);
    u32 atom=CALL(RegisterClassA,p);
    wr32(p+36,other);
    CHECK(atom && CALL(RegisterClassA,p)!=atom);
    u32 win=CALL(CreateWindowExA,0,atom,0,0,5,8,320,240,0,0,0,0);
    w_key(4,1);
    u32 win2=CALL(CreateWindowExA,0,other,0,0,30,40,200,200,0,0,0,0);
    CHECK(win && win2 && win!=win2 && CALL(GetMessageA,p,win,0x100,0x100));
    CALL(DispatchMessageA,p);
    CHECK(rd32(w_base+8200)==win && CALL(GetActiveWindow,0)==win2);
    CHECK(CALL(GetWindowRect,win2,p) && rd32(p)==30 && rd32(p+8)==230);
    CHECK(CALL(ClipCursor,p) && !CALL(SetCapture,win2) && CALL(SetCursorPos,120,120));
    w_apply(1,0,7); w_apply(1,4,0u-4);
    CHECK(CALL(GetCursorPos,p) && rd32(p)==127 && rd32(p+4)==116);
    CHECK(CALL(SetCursorPos,120,120) && CALL(GetCursorPos,p) && rd32(p)==120);
    CHECK(CALL(ClipCursor,0) && CALL(ReleaseCapture,0));
    CHECK(CALL(DestroyWindow,win2) && CALL(DestroyWindow,win));
    CHECK(CALL(UnregisterClassA,name,0) && CALL(UnregisterClassA,other,0));
}

static void os(void)
{
    u32 cmd=CALL(GetCommandLineA,0),p=w_alloc(256);
    CHECK(!strcmp(w_str(cmd),"\"C:" "\\sample.exe\" +map demo1"));
    wr8(cmd,0); CHECK(!rd8(CALL(GetCommandLineA,0)));
    CHECK(CALL(QueryPerformanceFrequency,p) && rd32(p)==1000000 && !rd32(p+4));
    CALL(Sleep,7);
    CHECK(CALL(QueryPerformanceCounter,p) && rd32(p)==w_ms*1000 && !rd32(p+4));
    u32 heap=CALL(HeapCreate,1,4096,0),b=CALL(HeapAlloc,heap,8,32);
    CHECK(b && !(b&15) && !rd32(b));
    wr32(b,123);
    b=CALL(HeapReAlloc,heap,8,b,64);
    CHECK(rd32(b)==123 && !rd32(b+48));
    CHECK(CALL(HeapFree,heap,0,b) && CALL(HeapDestroy,heap));
    CHECK(CALL(SetEnvironmentVariableA,w_string("ABC"),w_string("xyz")));
    u32 env=CALL(GetEnvironmentStringsW,0);
    CHECK(rd16(env)=='P' && CALL(FreeEnvironmentStringsW,env));
    CHECK(CALL(MultiByteToWideChar,0,0,w_string("Hello"),UINT32_MAX,p,6)==6);
    CHECK(CALL(WideCharToMultiByte,0,0,p,UINT32_MAX,p+16,6,0,0)==6 && !strcmp(w_str(p+16),"Hello"));
    CHECK(w_callback(0x101020,NULL,0,0)==1);
}

static void network(void)
{
    u32 data=w_alloc(400),p=w_alloc(16),flag=w_alloc(4);
    u32 dll=w_module("ws2_32.dll");
    CHECK(dll && w_export(dll,"bind")==CALL(GetProcAddress,dll,2));
    /* SysWOW64 export tables differ at ordinals 10 through 12. */
    CHECK(CALL(GetProcAddress,dll,10)==(0x90000000u|A_ioctlsocket));
    CHECK(CALL(GetProcAddress,dll,11)==(0x90000000u|A_inet_addr));
    CHECK(CALL(GetProcAddress,dll,12)==(0x90000000u|A_inet_ntoa));
    dll=w_module("wsock32.dll");
    CHECK(CALL(GetProcAddress,dll,11)==(0x90000000u|A_inet_ntoa));
    CHECK(CALL(GetProcAddress,dll,12)==(0x90000000u|A_ioctlsocket));
    CHECK(CALL(GetProcAddress,dll,10)==(0x90000000u|A_inet_addr));
    CHECK(!CALL(WSAStartup,0x101,data) && rd16(data)==0x101);
    CHECK(!CALL(WSAStartup,0x202,data) && !CALL(WSACleanup,0));
    u32 a=CALL(socket,2,2,17),b=CALL(socket,2,2,17);
    CHECK(a!=UINT32_MAX && b!=UINT32_MAX && a!=b);
    wr32(flag,1);
    CHECK(!CALL(ioctlsocket,a,0x8004667e,flag));
    u32 host=CALL(gethostbyname,w_string("localhost"));
    CHECK(host && rd32(rd32(rd32(host+12)))==0x0100007f && rd16(host+10)==4);
    wr16(p,2); wr16(p+2,CALL(htons,27901));
    CHECK(!CALL(bind,a,p,16));
    CHECK(CALL(bind,b,p,16)==UINT32_MAX && CALL(WSAGetLastError,0)==10048);
    wr16(p+2,CALL(htons,27910)); wr32(p+4,CALL(inet_addr,w_string("127.0.0.1")));
    CHECK(!CALL(bind,b,p,16) && CALL(ntohs,rd16(p+2))==27910);
    wr32(p+4,CALL(inet_addr,w_string("192.0.2.1")));
    CHECK(CALL(sendto,a,data,4,0,p,16)==UINT32_MAX && CALL(WSAGetLastError,0)==10051);
    CHECK(!CALL(closesocket,a) && !CALL(closesocket,b) && !CALL(WSACleanup,0));
}

static void display(void)
{
    u32 dc=CALL(GetDC,0),mem=CALL(CreateCompatibleDC,dc);
    CHECK(dc && mem && !(CALL(GetDeviceCaps,dc,38)&256));
    u32 p=w_alloc(1100),out=p+1080;
    wr32(p,40); wr32(p+4,320); wr32(p+8,240); wr16(p+12,1); wr16(p+14,8);
    u32 bmp=CALL(CreateDIBSection,dc,p,0,out,0,0),bits=rd32(out);
    u32 old=CALL(SelectObject,mem,bmp);
    CHECK(old && !CALL(DeleteObject,bmp));
    memset(w_ptr(bits+320*239,320,1),1,320);
    wr32(p+44,0x123456);
    CHECK(CALL(SetDIBColorTable,mem,0,256,p+40)==256);
    for (u32 i=0;i<3;++i) {
        CHECK(CALL(BitBlt,dc,0,0,320,240,mem,0,0,0xcc0020));
        CHECK(w_frames==i+1);
        if (!i) {
            u32 id=CALL(LoadLibraryA,w_string("one"));
            CHECK(id && CALL(FreeLibrary,id) && rd32(w_base+8192)==4);
        }
    }
    CHECK(CALL(SelectObject,mem,old)==bmp && CALL(DeleteObject,bmp));
    wr32(p+4,3); wr32(p+8,0u-2); wr16(p+14,32);
    bmp=CALL(CreateDIBSection,dc,p,0,out,0,0);
    CHECK(CALL(SelectObject,mem,bmp)==old);
    wr32(rd32(out),0xffabcdef);
    CHECK(CALL(BitBlt,dc,0,0,3,2,mem,0,0,0xcc0020));
    CHECK(CALL(DeleteDC,mem) && CALL(DeleteObject,bmp) && CALL(ReleaseDC,0,dc));
}

static u32 module_names(void)
{
    u32 out=w_alloc(4),kernel=CALL(GetModuleHandleA,w_string("kernel32"));
    CHECK(kernel && kernel==CALL(LoadLibraryExA,w_string("dir.v1/Kernel32.DLL."),0,0));
    CHECK(!CALL(GetModuleHandleA,w_string("kernel32.")) && CALL(GetLastError,0)==126);
    CHECK(CALL(GetModuleHandleExA,2,w_string("KERNEL32"),out) && rd32(out)==kernel);
    u32 path=w_string(".\\PlugIns\\ScriptLibraryR");
    CHECK(!CALL(GetModuleHandleA,path) && !CALL(LoadLibraryA,w_string("..\\ScriptLibraryR.dll")));
    u32 id=CALL(LoadLibraryA,path);
    CHECK(id==0x11000000 && CALL(GetModuleHandleA,w_string("scriptlibraryr.DLL"))==id);
    const wchar_t plugin[]=L".\\PlugIns/sCriptLibraryR",literal[]=L"ScriptLibraryR.";
    u32 w=w_alloc(sizeof plugin),dot=w_alloc(sizeof literal);
    memcpy(w_ptr(w,sizeof plugin,1),plugin,sizeof plugin);
    memcpy(w_ptr(dot,sizeof literal,1),literal,sizeof literal);
    CHECK(CALL(GetModuleHandleW,w)==id && !CALL(LoadLibraryW,dot));
    CHECK(CALL(LoadLibraryW,w)==id && CALL(FreeLibrary,id));
    CHECK(CALL(LoadLibraryExW,w,0,0)==id && CALL(FreeLibrary,id));
    CHECK(CALL(GetModuleHandleExW,0,w,out) && rd32(out)==id && CALL(FreeLibrary,id));
    CHECK(CALL(GetModuleHandleExA,6,id+4112,out) && rd32(out)==id);
    CHECK(!CALL(GetModuleHandleExW,2,dot,out) && !rd32(out));
    CHECK(CALL(GetModuleHandleExA,2,path,out) && rd32(out)==id);
    return id;
}

void xb_fn_00101000(XbCpu *c)
{
    os();
    u32 name=w_string("one"),id=CALL(LoadLibraryA,name);
    if (fault("attach")) {
        CHECK(!id && !CALL(GetModuleHandleA,name));
        fprintf(stderr,"expected failure\n"); w_abi(c,0,0); return;
    }
    CHECK(id==0x10000000 && CALL(LoadLibraryA,w_string("C:" "\\ONE.dll"))==id);
    CHECK(CALL(FreeLibrary,id) && CALL(GetModuleHandleA,name)==id);
    u32 other=module_names();
    CHECK(!CALL(GetProcAddress,id,w_string("sample")) && CALL(GetLastError,0)==127);
    u32 target=CALL(GetProcAddress,id,w_string("Sample")),generation=w_instance(target);
    CHECK(w_callback(target,NULL,0,0)==73);
    CHECK(CALL(FreeLibrary,id) && !CALL(GetModuleHandleA,name) && !w_span(target,1,0));
    if (fault("unload")) w_callback(target,NULL,0,0);
    CHECK(CALL(LoadLibraryA,name)==id && w_instance(target)!=generation);
    if (fault("stale")) w_guard(target,generation);
    CHECK(CALL(FreeLibrary,id) && CALL(FreeLibrary,other) && rd32(w_base+8192)==3);
    if (fault("busy")) { fprintf(stderr,"expected failure\n"); w_abi(c,0,0); return; }
    network();
    test_audio();
    display();
    test_flip();
    fprintf(stderr,"stage complete\n");
    w_abi(c,0,0);
}
