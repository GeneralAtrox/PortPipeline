/* Synthetic guest only. The same serialized bytes must be recovered after
   running, deleting and rewinding suspended work on every toolchain. */
#include "w64.h"
#include <windows.h>
#include <assert.h>

#define BASE 0x140000000ull
#define W(s) w_copy(m,L##s,sizeof(L##s))
#define E() GET(m->d.scratch+48,4)
#define ARG(j,v) PUT(m->cpu.rsp+8+8*(j),8,v)
static Machine machine;
static u8 image[0x5000];
static u64 call(Machine *m,Service s,const char *name,u64 a,u64 b,u64 c,u64 d)
{
    m->cpu.rcx=a;m->cpu.rdx=b;m->cpu.r8=c;m->cpu.r9=d;
    return s(m,name);
}
#define RUN(f,n,a,b,c,d) call(m,w_##f,#n,a,b,c,d)
#include "w64_wave2.h"
static X64_PART switch_back(X64Cpu *c)
{
    Machine *m=c->context;
    u64 p=c->rcx;
    PUT(p+8,8,GET(p+8,8)+1);
    c->rcx=GET(p,8);
    xpush(c,BASE+0x1010,8);c->rip=IMPORT64;
}
static X64_PART finish(X64Cpu *c)
{
    Machine *m=c->context;
    u64 p=GET(GET(c->gs_base+32,8),8);
    PUT(p+8,8,GET(p+8,8)+1);
    c->rcx=GET(p,8);
    xpush(c,0,8);c->rip=IMPORT64;
}
static X64_PART increment(X64Cpu *c)
{
    Machine *m=c->context;
    PUT(c->rcx,4,GET(c->rcx,4)+1);
    c->rip=xpop(c,8);
}
static X64_PART row(X64Cpu *c){c->rax=c->rdx;c->rip=xpop(c,8);}
static X64_PART caught(X64Cpu *c){c->rax=BASE+0x1040;c->rip=xpop(c,8);}
static const WEntry code[]={
    {BASE+0x1000,switch_back},{BASE+0x1010,finish},{BASE+0x1020,increment},
    {BASE+0x1030,row},{BASE+0x1040,caught},{BASE+0x1050,dialog_proc}
};
static const WSection sections[]={{0x1000,0x5000,0xc0000040}};
static const u32 callbacks[]={0},handlers[]={0x80002108};
static const WModule modules[]={{
    "guest.exe",0,sizeof image,0,0x2000,1,0,0,0,0,callbacks,NULL,handlers,1
}};
static const WImport imports[]={{0x1100,"SwitchToFiber",w_fibers},{0x1108,"WaitOnAddress",w_threads}};
const WProgram program={
    .base=BASE,.length=sizeof image,.code=code,.ncode=6,.sections=sections,.nsec=1,
    .modules=modules,.nmod=1,.imports=imports,.count=2,.arena_mib=64
};
static void files(Machine *m,u64 buf)
{
    u64 a=W("G:\\wave\\a.sav"),b=W("wave\\b.sav");
    assert(RUN(paths,PathCanonicalizeW,buf,W("wave\\x\\..\\a.sav"),0,0));
    assert(!wcscmp(w_wide(m,a),w_wide(m,buf)));
    assert(!RUN(paths,MoveFileW,W("..\\escape"),b,0,0));
    assert(!RUN(paths,ShellExecuteExW,buf,0,0,0) && E()==87);
    PUT(buf,4,112);assert(!RUN(paths,ShellExecuteExW,buf,0,0,0) && E()==5);
    ARG(4,2);ARG(5,0);
    u64 h=RUN(files,CreateFileW,a,GENERIC_WRITE,0,0);
    assert(h!=BAD64);
    ARG(4,0);assert(RUN(files,WriteFile,h,w_copy(m,"wave",4),4,buf));
    assert(!RUN(paths,SetFileTime,BAD64,0,0,0) && E()==6);
    PUT(buf,8,123456789);assert(RUN(paths,SetFileTime,h,0,0,buf));
    assert(RUN(files,CloseHandle,h,0,0,0));
    assert(RUN(paths,MoveFileW,a,b,0,0));
    assert(RUN(paths,PathFileExistsW,b,0,0,0));
    ARG(4,3);h=RUN(files,CreateFileW,b,GENERIC_READ,0,0);
    assert(h!=BAD64 && RUN(file_info,GetFileTime,h,0,0,buf+8));
    assert(GET(buf+8,8)==123456789);
    assert(RUN(storage,GetFileAttributesExW,b,0,buf+32,0));
    assert(GET(buf+52,8)==123456789);
    assert(!RUN(paths,SetFileTime,h,0,0,buf) && E()==5);
    assert(RUN(files,CloseHandle,h,0,0,0));
}
static void pipes(Machine *m,u64 buf)
{
    u64 path=W("\\\\.\\pipe\\guest");
    ARG(4,128);ARG(5,128);ARG(6,0);ARG(7,0);
    assert(RUN(pipes,CreateNamedPipeW,W("\\\\host\\pipe\\external"),3,7,1)==BAD64);
    u64 server=RUN(pipes,CreateNamedPipeW,path,3,7,1);
    assert(server!=BAD64 && RUN(pipes,WaitNamedPipeW,path,0,0,0));
    memset(M(buf,256),0,256);
    assert(!RUN(pipes,ConnectNamedPipe,server,buf,0,0) && E()==ERROR_IO_PENDING);
    ARG(4,3);
    u64 client=RUN(files,CreateFileW,path,GENERIC_READ|GENERIC_WRITE,0,0);
    assert(client!=BAD64 && !GET(buf,8));
    ARG(4,0);ARG(5,0);ARG(6,0);
    assert(RUN(pipes,GetNamedPipeHandleStateW,client,buf,buf+8,0));
    assert(GET(buf+8,4)==1 && GET(buf,4)==3);
    PUT(buf+16,4,88);
    assert(RUN(files,WriteFile,server,buf+16,4,buf));
    ARG(4,4);ARG(5,buf+32);
    assert(RUN(pipes,TransactNamedPipe,client,buf+8,4,buf+24));
    assert(GET(buf+24,4)==88 && GET(buf+32,4)==4);
    ARG(4,0);assert(RUN(files,ReadFile,server,buf+24,4,buf));
    assert(GET(buf+24,4)==1);
    assert(RUN(files,CloseHandle,server,0,0,0) && RUN(files,CloseHandle,client,0,0,0));
    assert(!RUN(pipes,WaitNamedPipeW,path,0,0,0) && E()==ERROR_FILE_NOT_FOUND);
}
static void resources(Machine *m,u64 buf)
{
    u64 p=BASE+0x3000,exe=W("G:\\guest.exe");
    assert(RUN(pe_resources,LoadLibraryExA,w_copy(m,"guest.exe",10),0,0,0)==BASE);
    assert(!RUN(pe_resources,LoadLibraryExA,w_copy(m,"ntdll",6),0,0,0) && E()==126);
    assert(RUN(pe_resources,SetDllDirectoryW,W("bin"),0,0,0));
    assert(RUN(pe_resources,GetDllDirectoryW,260,buf,0,0)==6);
    assert(!wcscmp(w_wide(m,buf),L"G:\\bin"));
    for(u32 j=0;j<3;j++){
        u64 at=p+32*j;
        PUT(at+14,2,1);PUT(at+16,4,j==0?16:j==1?1:1033);
        PUT(at+20,4,j<2?0x80000000u+32*(j+1):96);
    }
    PUT(p+96,4,0x3100);PUT(p+100,4,92);
    PUT(p+256,2,92);PUT(p+258,2,52);
    memcpy(M(p+262,32),L"VS_VERSION_INFO",32);PUT(p+296,4,0xfeef04bd);
    u64 h=RUN(pe_resources,FindResourceW,0,1,16,0);
    assert(h==p+96 && RUN(pe_resources,SizeofResource,BASE,h,0,0)==92);
    assert(RUN(pe_resources,LoadResource,BASE,h,0,0)==p+256);
    assert(RUN(pe_resources,LockResource,p+256,0,0,0)==p+256);
    assert(RUN(pe_resources,GetFileVersionInfoSizeW,exe,buf,0,0)==92);
    assert(!RUN(pe_resources,GetFileVersionInfoW,exe,0,91,buf) && E()==122);
    assert(RUN(pe_resources,GetFileVersionInfoW,exe,0,92,buf));
    assert(RUN(pe_resources,VerQueryValueW,buf,W("\\"),buf+96,buf+104));
    assert(GET(buf+104,4)==52 && GET(GET(buf+96,8),4)==0xfeef04bd);
    assert(RUN(pe_resources,EnumProcessModules,BAD64,buf,8,buf+8));
    assert(GET(buf,8)==BASE && GET(buf+8,4)==8);
    assert(!RUN(pe_resources,PssCaptureSnapshot,BAD64,0,0,buf));
    h=GET(buf,8);
    assert(RUN(pe_resources,PssQuerySnapshot,h,0,buf+16,4)==ERROR_BAD_LENGTH);
    assert(!RUN(pe_resources,PssQuerySnapshot,h,0,buf+16,1024) && GET(buf+44,4)==1);
    assert(!RUN(pe_resources,PssFreeSnapshot,BAD64,h,0,0));
}
static u64 registry(Machine *m,u64 buf)
{
    u64 key=W("Software\\Wave"),n=W("Value");
    assert(!RUN(registry,RegCreateKeyW,0x80000001,key,buf,0));
    u64 h=GET(buf,8);
    ARG(4,buf+8);ARG(5,4);PUT(buf+8,4,42);
    assert(!RUN(registry,RegSetValueExW,h,n,0,4));
    ARG(4,0);ARG(5,buf+32);ARG(6,buf+40);ARG(7,buf+48);
    PUT(buf+48,4,4);PUT(buf+8,4,5);
    assert(RUN(registry,RegEnumValueW,h,0,buf+16,buf+8)==234);
    PUT(buf+8,4,6);
    assert(!RUN(registry,RegEnumValueW,h,0,buf+16,buf+8));
    assert(!wcscmp(w_wide(m,buf+16),L"Value") && GET(buf+40,4)==42 && GET(buf+32,4)==4);
    assert(RUN(registry,RegEnumValueW,h,1,buf+16,buf+8)==259);
    assert(RUN(registry,RegSaveKeyW,h,0,0,0)==1314);
    ARG(4,buf+56);ARG(5,buf+60);ARG(6,buf+64);PUT(buf+64,4,4);
    assert(!RUN(registry,RegGetValueW,h,0,n,RRF_RT_REG_DWORD));
    assert(GET(buf+60,4)==42 && GET(buf+56,4)==REG_DWORD);
    return h;
}
static void display(Machine *m,u64 buf)
{
    memset(M(buf,1024),0,1024);
    PUT(buf+8,4,20);PUT(buf+12,4,20);
    assert(RUN(display_config,MonitorFromRect,buf,0,0,0)==1);
    PUT(buf,4,5000);assert(!RUN(display_config,MonitorFromRect,buf,0,0,0));
    assert(RUN(display_config,MonitorFromRect,buf,2,0,0)==1);
    assert(!RUN(display_config,GetDisplayConfigBufferSizes,2,buf,buf+8,0));
    assert(GET(buf,4)==1 && GET(buf+8,4)==2);
    ARG(4,buf+256);ARG(5,0);PUT(buf,4,0);
    assert(RUN(display_config,QueryDisplayConfig,2,buf,buf+32,buf+8)==122);
    PUT(buf,4,1);assert(!RUN(display_config,QueryDisplayConfig,2,buf,buf+32,buf+8));
    assert(GET(buf+272,4)==1280 && GET(buf+276,4)==720);
    ARG(4,0);ARG(5,0);ARG(6,400);ARG(7,300);ARG(8,0);
    u64 hwnd=RUN(windows,CreateWindowExW,0,0,0,WS_VISIBLE);
    assert(hwnd && RUN(display_config,GetActiveWindow,0,0,0,0)==hwnd);
    assert(RUN(display_config,GetWindowLongA,hwnd,(u32)GWL_STYLE,0,0)==WS_VISIBLE);
    assert(RUN(windows,GetWindowPlacement,hwnd,buf,0,0)==0);
    PUT(buf,4,sizeof(WINDOWPLACEMENT));assert(RUN(windows,GetWindowPlacement,hwnd,buf,0,0));
    PUT(buf+28,4,7);assert(RUN(display_config,SetWindowPlacement,hwnd,buf,0,0));
    assert(m->d.windows[0].x==7);
    assert(RUN(display_config,MsgWaitForMultipleObjectsEx,0,0,0,QS_ALLINPUT)==WAIT_TIMEOUT);
    assert(RUN(display_config,PostThreadMessageA,1,WM_USER,1,2));
    assert(!RUN(display_config,MsgWaitForMultipleObjectsEx,0,0,0,QS_POSTMESSAGE));
}
static void unwind_test(Machine *m,u64 buf)
{
    u64 range=BASE+0x8000,callback=BASE+0x1030;
    PUT(buf,4,0);PUT(buf+4,4,32);PUT(buf+8,4,64);
    ARG(4,buf);ARG(5,0);
    assert(!RUN(exception,RtlInstallFunctionTableCallback,range,range,32,callback));
    assert(RUN(exception,RtlInstallFunctionTableCallback,range+3,range,32,callback));
    assert(RUN(exception,RtlLookupFunctionEntry,range+5,buf+16,0,0)==buf);
    assert(GET(buf+16,8)==range);
    assert(RUN(exception,RtlDeleteFunctionTable,range+3,0,0,0));
    assert(!RUN(exception,RtlLookupFunctionEntry,range+5,buf+16,0,0));
    assert(!RUN(exception,RtlDeleteFunctionTable,range+3,0,0,0));
}
static void crt(Machine *m,u64 buf)
{
    u64 str=W("abca");
    assert(RUN(vcruntime,wcschr,str,'a',0,0)==str);
    assert(RUN(vcruntime,wcsrchr,str,'a',0,0)==str+6);
    assert(RUN(vcruntime,wcsstr,str,W("bc"),0,0)==str+2);
    assert(RUN(vcruntime,wcschr,str,0,0,0)==str+8);
    PUT(m->d.brk-2,2,'x');
    assert(!RUN(vcruntime,wcschr,m->d.brk-2,'x',0,0));
    u64 col=BASE+0x4000,vt=col+64,hier=col+128,type=col+256;
    PUT(buf,8,vt);PUT(vt-8,8,col);PUT(col,4,1);PUT(col+20,4,0x4000);
    PUT(col+12,4,0x4100);PUT(col+16,4,0x4080);PUT(hier+8,4,1);PUT(hier+12,4,0x4090);
    PUT(hier+16,4,0x40a0);PUT(hier+32,4,0x4100);PUT(hier+44,4,UINT32_MAX);
    memcpy(M(type+16,9),".?AVFoo@@",9);
    assert(RUN(vcruntime,__RTtypeid,buf,0,0,0)==type);
    ARG(4,0);
    assert(RUN(vcruntime,__RTDynamicCast,buf,0,type,type)==buf);
    assert(!RUN(vcruntime,__RTDynamicCast,buf,0,type,type+80));
    u64 text=RUN(vcruntime,__std_type_info_name,type+8,0,0,0);
    assert(!strcmp(STR(text),"class Foo"));
    PUT(buf,8,w_copy(m,"message",8));PUT(buf+8,1,1);
    RUN(vcruntime,__std_exception_copy,buf,buf+16,0,0);
    assert(GET(buf,8)!=GET(buf+16,8) && !strcmp(STR(GET(buf+16,8)),"message"));
    RUN(vcruntime,__std_exception_destroy,buf+16,0,0,0);
    assert(!GET(buf+16,8));
    assert(RUN(vcruntime,__CxxFrameHandler3,0,0,0,0)==1);
    assert(RUN(vcruntime,__CxxFrameHandler4,0,0,0,0)==1);
    /* One FH3 try block, one state, one catch-all and a guest continuation. */
    u64 rowpc=BASE+0x2000,info=BASE+0x2200;
    PUT(rowpc,4,0x1000);PUT(rowpc+4,4,0x1100);PUT(rowpc+8,4,0x2100);
    PUT(BASE+0x2100,1,9);PUT(BASE+0x2104,4,0x1040);PUT(BASE+0x2108,4,0x2200);
    PUT(info,4,0x19930522);PUT(info+4,4,1);PUT(info+8,4,0x2300);
    PUT(info+12,4,1);PUT(info+16,4,0x2320);PUT(info+20,4,1);PUT(info+24,4,0x2340);
    PUT(BASE+0x2300,4,UINT32_MAX);PUT(BASE+0x232c,4,1);PUT(BASE+0x2330,4,0x2360);
    PUT(BASE+0x2340,4,0x1000);PUT(BASE+0x236c,4,0x1040);
    PUT(m->cpu.rsp,8,BASE+0x1010);PUT(m->cpu.rsp+8,8,0);
    RUN(vcruntime,_CxxThrowException,buf,BASE+0x2400,0,0);
    assert(!m->stopped && m->cpu.rip==BASE+0x1040);
}
static void scheduling(Machine *m,u64 buf,u64 key)
{
    memset(M(buf,1024),0,1024);
    assert(!RUN(scheduling,InitializeProcThreadAttributeList,0,2,0,buf));
    assert(E()==122 && GET(buf,8)==64);
    assert(RUN(scheduling,InitializeProcThreadAttributeList,buf+16,2,0,buf));
    ARG(4,8);ARG(5,0);ARG(6,0);
    assert(RUN(scheduling,UpdateProcThreadAttribute,buf+16,0,0x20000,buf));
    assert(!RUN(scheduling,UpdateProcThreadAttribute,buf+16,0,0x20000,buf));
    RUN(scheduling,DeleteProcThreadAttributeList,buf+16,0,0,0);
    assert(RUN(scheduling,GetNumaNodeProcessorMaskEx,0,buf,0,0) && GET(buf,8)==3);
    u64 alarm=RUN(scheduling,CreateWaitableTimerExW,0,0,1,0);
    PUT(buf+64,8,-10000);ARG(4,buf+72);
    assert(alarm && RUN(scheduling,SetWaitableTimerEx,alarm,buf+64,0,BASE+0x1020));
    assert(RUN(winapi,SleepEx,1,1,0,0)==WAIT_IO_COMPLETION && GET(buf+72,4)==1);
    assert(RUN(files,CloseHandle,alarm,0,0,0));
    u64 label=W("guest-event");
    u64 event=RUN(scheduling,CreateEventExW,0,label,2,0);
    assert(event && RUN(scheduling,OpenEventW,1,0,label,0)==event);
    assert(!RUN(extra,WaitForSingleObject,event,0,0,0));
    assert(RUN(extra,WaitForSingleObject,event,0,0,0)==258);
    assert(!RUN(threads,WaitOnAddress,buf,buf,3,0) && E()==87);
    assert(!RUN(threads,WaitOnAddress,buf,buf,4,0) && E()==1460);
    u64 wait=buf+160,handles[3];
    for(int i=0;i<3;i++){
        handles[i]=w_spawn(m,IMPORT64+8,wait);
        assert(handles[i]);
        X64Cpu c;
        memcpy(&c,m->d.jobs[i].regs,sizeof m->d.jobs[i].regs);
        c.rdx=wait+4;c.r8=4;c.r9=INFINITE;
        memcpy(m->d.jobs[i].regs,&c,sizeof m->d.jobs[i].regs);
    }
    w_schedule(m,32);
    RUN(threads,WakeByAddressSingle,wait,0,0,0);w_schedule(m,32);
    assert(GET(handles[0],4) && !GET(handles[1],4) && !GET(handles[2],4));
    u64 fiber_data=buf+256,main=RUN(fibers,ConvertThreadToFiber,buf,0,0,0);
    PUT(fiber_data,8,main);
    u64 f=RUN(fibers,CreateFiber,0,BASE+0x1000,fiber_data,0);
    assert(main && f);
    u64 save=m->cpu.rsp;
    m->cpu.rcx=f;xpush(&m->cpu,BASE+0x1040,8);m->cpu.rip=IMPORT64;
    for(int j=0;j<3;j++) w_step(m);
    assert(GET(fiber_data+8,8)==1 && m->cpu.rsp==save && m->cpu.rip==BASE+0x1040);
    u64 hits=buf+384,timer=buf+400;
    assert(RUN(scheduling,QueueUserAPC,BASE+0x1020,BAD64-1,hits,0));
    ARG(4,2);ARG(5,0);ARG(6,0);
    assert(RUN(scheduling,CreateTimerQueueTimer,timer,0,BASE+0x1020,hits));
    Wave2 wave=wave_start(m);
    u32 size=w_size(m);
    u8 *before=malloc(size),*after=malloc(size);
    assert(before && after);
    w_snapshot(m,before,0);
    FILE *state=fopen("checkpoint.bin","wb");
    assert(state && fwrite(before,1,size,state)==size && !fclose(state));
    for(int pass=0;pass<2;pass++){
        wave_mutate(m,&wave);
        assert(!RUN(registry,RegDeleteValueA,key,w_copy(m,"Value",6),0,0));
        RUN(threads,WakeByAddressAll,wait,0,0,0);w_schedule(m,32);
        assert(GET(handles[1],4) && GET(handles[2],4));
        assert(RUN(winapi,SleepEx,0,1,0,0)==WAIT_IO_COMPLETION && GET(hits,4)==1);
        w_delay(m,2);assert(GET(hits,4)==2);
        assert(RUN(scheduling,DeleteTimerQueueTimer,0,GET(timer,8),0,0));
        m->cpu.rcx=f;xpush(&m->cpu,BASE+0x1040,8);m->cpu.rip=IMPORT64;
        for(int j=0;j<3;j++) w_step(m);
        assert(GET(fiber_data+8,8)==2 && m->cpu.rsp==save);
        RUN(fibers,DeleteFiber,f,0,0,0);
        assert(RUN(fibers,ConvertFiberToThread,0,0,0,0));
        assert(w_restore(m,before,size) && w_size(m)==size);
        w_snapshot(m,after,0);assert(!memcmp(before,after,size));
    }
    free(before);free(after);
}
int main(void)
{
    Machine *m=&machine;
    IMAGE_DOS_HEADER *dos=(void *)image;
    dos->e_magic=0x5a4d;dos->e_lfanew=128;
    IMAGE_NT_HEADERS64 *nt=(void *)(image+128);
    nt->Signature=0x4550;
    nt->OptionalHeader.DataDirectory[2].VirtualAddress=0x3000;
    nt->OptionalHeader.DataDirectory[2].Size=512;
    assert(w_load(m,&program,image,BASE) && w_save_root(m,"data"));
    m->steady=1;m->cpu.rsp-=256;
    u64 buf=w_alloc(m,2048);
    files(m,buf);pipes(m,buf);resources(m,buf);display(m,buf);
    unwind_test(m,buf);crt(m,buf);
    u64 h=registry(m,buf);
    scheduling(m,buf,h);
    w_destroy(m);return 0;
}
