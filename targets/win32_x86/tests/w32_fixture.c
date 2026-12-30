/* Guest-facing ABI fixtures linked with the production host and loader. */
#include <windows.h>
#include "w32_fixture.h"
#include "w32_windows.h"
#include "base.h"

static u32 timers,thread_event,tls,keys,messages;
#include "w32_calls.h"

void xb_fn_00101010(XbCpu *c)
{
    CHECK(w_thread->tid!=1 && rd32(c->esp+12)==77);
    if (++timers==3) CHECK(!CALL(timeKillEvent,rd32(c->esp+4)));
    CHECK(w_callback(w_base+0x1050,NULL,0,0)==502);
    CHECK(w_callback(w_base+0x1090,NULL,0,0)==0x27f);
    c->edi=42;
    w_abi(c,7,5);
}

void xb_fn_00101020(XbCpu *c)
{
    CHECK(w_thread->tid==2 && rd32(c->fs_base+24)==c->fs_base);
    CHECK(CALL(TlsGetValue,tls)==0);
    CHECK(CALL(SetEvent,thread_event));
    w_abi(c,0,0); /* CRT start fallback, plain RET */
}

void xb_fn_00101030(XbCpu *c)
{
    ++messages;
    w_abi(c,rd32(c->esp+8)==0x81,4);
}

void xb_fn_00101040(XbCpu *c)
{
    ++keys;
    w_abi(c,0,3);
}

static void heap_growth(void)
{
    u32 heap=w_heap(A_HeapCreate,ARGS(0,4096,0));
    CHECK(heap);
    /* Exhaust any larger free blocks left by the device tests before
     * checking that growing a fresh 16-byte block releases its old VA. */
    for (u32 i=1;i<32768;++i) CHECK(w_heap(A_HeapAlloc,ARGS(heap,0,16)));
    u32 last=w_heap(A_HeapAlloc,ARGS(heap,0,16));
    CHECK(last);
    wr32(last,123);
    u32 moved=w_heap(A_HeapReAlloc,ARGS(heap,8,last,64));
    CHECK(moved && moved!=last && rd32(moved)==123 && !rd32(moved+48));
    CHECK(w_heap(A_HeapAlloc,ARGS(heap,0,16))==last);
    CHECK(w_heap(A_HeapDestroy,ARGS(heap)));
}

/* A replay from boot runs this again against the finished disk. Call the
 * handlers directly, so the guest clock and the audio golden stay put. */
static u32 make(u32 name) { return w_journal(A_CreateDirectoryA,ARGS(name,0),w_file); }

static void folders(void)
{
    u32 kept=w_string("kept"),gone=w_string("gone"),out=w_alloc(36);
    CHECK(w_extended(A_GetFileAttributesA,ARGS(kept,0,0))==UINT32_MAX && make(kept));
    CHECK(w_extended(A_GetFileAttributesExA,ARGS(kept,0,out)) && rd32(out)==16);
    CHECK(make(gone) && w_path_api(A_SetFileAttributesA,ARGS(gone,2)) && w_path_api(A_RemoveDirectoryA,ARGS(gone,0)));
    CHECK(w_extended(A_GetFileAttributesA,ARGS(gone,0,0))==UINT32_MAX);
}

static void files(void)
{
    folders();
    u32 name=w_string("data\\File.Dat"),buf=w_alloc(512),n=buf+400;
    u32 h=CALL(CreateFileA,name,0x80000000u,1,0,3,0,0);
    CHECK(h!=UINT32_MAX && CALL(GetFileType,h)==1);
    CHECK(CALL(ReadFile,h,buf,20,n,0) && rd32(n)==5 && !memcmp(w_ptr(buf,5,0),"abcde",5));
    CHECK(CALL(ReadFile,h,buf,1,n,0) && !rd32(n));
    CHECK(CALL(SetFilePointer,h,1,0,0)==1);
    CHECK(CALL(CloseHandle,h));
    CHECK(CALL(CreateFileA,name,0x40000000u,1,0,1,0,0)==UINT32_MAX);
    h=CALL(CreateFileA,name,0xc0000000u,1,0,3,0,0);
    CHECK(h!=UINT32_MAX);
    wr8(buf,'Z');
    CHECK(CALL(WriteFile,h,buf,1,n,0) && rd32(n)==1);
    CHECK(CALL(CloseHandle,h));
    h=CALL(FindFirstFileA,w_string("DATA\\*.dat"),buf);
    CHECK(h!=UINT32_MAX && !_stricmp(w_str(buf+44),"file.dat"));
    CHECK(!CALL(FindNextFileA,h,buf) && CALL(GetLastError,0)==18);
    CHECK(CALL(FindClose,h));
    CHECK(CALL(CreateFileA,w_string("..\\bad"),0x40000000u,0,0,2,0,0)==UINT32_MAX);
    CHECK(CALL(DosDateTimeToFileTime,0x2821,0,buf));
    CHECK(CALL(FileTimeToDosDateTime,buf,buf+8,buf+10) && rd16(buf+8)==0x2821);
}

static void process(XbCpu *c)
{
    CHECK(rd32(c->fs_base)==UINT32_MAX && rd32(c->fs_base+24)==c->fs_base);
    CHECK(c->esp<rd32(c->fs_base+4) && c->esp>rd32(c->fs_base+8));
    CHECK(xb_selector(c,4)==0x3b && c->fcw==0x27f);
    tls=CALL(TlsAlloc,0);
    CHECK(CALL(TlsSetValue,tls,123));
    u32 name=w_string("test"),m=CALL(CreateMutexA,0,1,name);
    CHECK(m && CALL(GetLastError,0)==0);
    CHECK(CALL(CreateMutexA,0,0,name)==m && CALL(GetLastError,0)==183);
    CHECK(!CALL(WaitForSingleObject,m,0));
    CHECK(CALL(ReleaseMutex,m) && CALL(ReleaseMutex,m) && !CALL(ReleaseMutex,m));
    u32 event=CALL(CreateEventA,0,1,0,0);
    CHECK(CALL(WaitForSingleObject,event,3)==258 && CALL(SetEvent,event));
    CHECK(!CALL(WaitForSingleObject,event,0) && !CALL(WaitForSingleObject,event,0));
    CHECK(!CALL(CreateProcessA,0,0,0,0,0,0,0,0,0,0) && CALL(GetLastError,0)==2);
    u32 p=CALL(VirtualAlloc,0,4097,0x3000,4),old=w_alloc(4);
    CHECK(p && !rd32(p));
    wr32(p+4094,12345);
    CHECK(CALL(VirtualProtect,p,8192,2,old) && rd32(old)==4 && !w_span(p,1,1));
    CHECK(CALL(VirtualFree,p,0,0x8000) && !w_span(p,1,0));
    thread_event=CALL(CreateEventA,0,0,0,0);
    u32 worker=CALL(CreateThread,0,0,w_base+0x1020,0,0,old);
    CHECK(worker && !CALL(WaitForSingleObject,thread_event,10));
    CHECK(!CALL(WaitForSingleObject,worker,10) && CALL(WaitForSingleObject,thread_event,0)==258);
    CHECK(CALL(TlsGetValue,tls)==123 && CALL(TlsFree,tls));
    CHECK(CALL(TlsAlloc,0)==tls && !CALL(TlsGetValue,tls));
    xb_port_out(0x43,8,0);
    u32 low=xb_port_in(0x40,8),high=xb_port_in(0x40,8);
    CHECK((low|(high<<8))==((0u-(u32)(xb_rdtsc()*1193182/2000000000))&65535));
    CHECK(CALL(timeSetEvent,4,1,w_base+0x1010,77,1));
    c->edi=123;
    w_advance(20);
    CHECK(timers==3 && c->edi==123);
    timers=0;
    CHECK(CALL(timeSetEvent,40,10,w_base+0x1010,77,1));
    u32 start=w_ms;
    while (CALL(timeGetTime,0)-start<90) {}
    CHECK(timers==2);
    for (u32 i=0;i<2048*80;++i) xb_tick(c,c->esp);
    CHECK(timers==3 && c->edi==123);
    CHECK(w_callback(w_base+0x1060,NULL,0,0)==1);
}

static void user(void)
{
    u32 p=w_alloc(128);
    wr32(p+4,w_base+0x1030);
    CHECK(CALL(RegisterClassA,p));
    CHECK(CALL(CreateWindowExA,0,1,0,0,0,0,640,480,0,0,0,0));
    CHECK(CALL(SetWindowsHookExA,2,w_base+0x1040,0,0));
    w_key(4,1);
    CHECK(keys==1 && CALL(GetKeyState,'A'));
    while (CALL(PeekMessageA,p,0,0,0,1)) CALL(DispatchMessageA,p);
    CHECK(messages>=7 && CALL(UnhookWindowsHookEx,1));
    /* Arrows, F1 and Ctrl+1 type nothing. The rest is a US layout. */
    static const u8 typed[][4]={{65,0,0,'a'},{65,1,0,'A'},{65,0,1,1},{40,0,0,0},{112,0,0,0},{13,0,0,13},
        {8,0,0,8},{'1',1,0,'!'},{'1',0,1,0},{101,0,0,'5'},{109,0,0,'-'},{189,1,0,'_'},{222,1,0,'"'},{45,0,0,0}};
    for (u32 i=0;i<sizeof typed/4;++i) CHECK(w_character(typed[i][0],typed[i][1],typed[i][2])==typed[i][3]);
    CHECK(invoke(0x90000000u|A_wsprintfA,ARGS(p,w_string("%08X %s"),42,w_string("ok")),4,0)==11);
    CHECK(!strcmp(w_str(p),"0000002A ok"));
    u32 module=CALL(LoadLibraryA,w_string("USER32"));
    u32 token=CALL(GetProcAddress,module,w_string("MessageBoxExA"));
    CHECK(token>>28==9 && invoke(token,ARGS(0,p,0,0,0),5,0)==1);
}

void xb_fn_00101000(XbCpu *c)
{
    if (host_arg("--wall-fixture")) {
        timers=0;
        test_wall(c);
        w_abi(c,0,0);
        return;
    }
    timers=keys=messages=0;
    const char *fault=host_arg("--fault");
    u32 slot=w_imports(0)->slot;
    if (fault && !strcmp(fault,"host")) RaiseException(0xe0424242u,0,0,NULL);
    if (fault && !strcmp(fault,"guest")) CALL(RaiseException,77,0,0,0);
    if (fault && !strcmp(fault,"write")) {
        wr8(w_entry,1);
    }
    if (fault && !strcmp(fault,"selector")) xb_set_selector(c,2,0);
    if (fault && !strcmp(fault,"opcode")) {
        CHECK(CALL(VirtualProtect,w_base+0x6000,4,64,w_alloc(4)));
        wr16(w_base+0x6000,0x0b0f);
        w_callback(w_base+0x6000,NULL,0,0);
    }
    if (fault && !strcmp(fault,"unknown")) xb_calli(c,0xafffffffu,99);
    CHECK(rd8(w_entry)==0xc3 && !w_span(w_base,1,1) && !w_span(w_base+w_size,1,0));
    CHECK(!w_span(w_base+4095,2,1) && rd32(w_base+0x4ffc)==0);
    wr32(w_base+0x4ffc,42);
    CHECK(invoke(slot,ARGS(0),0,1)==1);
    CHECK(invoke(rd32(slot),ARGS(0),0,0)==1);
    CHECK(w_callback(w_base+0x1050,NULL,0,0)==502);
    process(c);
    files();
    user();
    test_code();
    test_devices();
    heap_growth();
    fprintf(stderr,"M1 synthetic complete\n");
    w_abi(c,0,0);
}

void xb_fn_00101070(XbCpu *c)
{
    u32 b=c->eax;
    wr32(b,c->ebx); wr32(b+8,c->edx);
    wr32(b+24,rd32(c->esp)); wr32(b+28,c->esp+4);
    wr32(b+44,rd32(c->fs_base));
    w_abi(c,0,0);
}

void xb_fn_00101080(XbCpu *c)
{
    const char *fault=host_arg("--fault");
    u32 b=c->eax,value=c->edx;
    if (fault && !strcmp(fault,"jump")) wr32(b+24,rd32(b+24)+1);
    c->ebx=rd32(b); c->edx=rd32(b+8);
    c->esp=rd32(b+28)-4;
    wr32(c->esp,rd32(b+24));
    w_abi(c,value,0);
}
