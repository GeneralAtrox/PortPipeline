/* Run compiler-generated guest code through the actual Win64 dispatcher. */
#include "w64.h"
#include <windows.h>
#include <assert.h>

static void idle(u32 ms){Sleep(ms);}
static Machine machine;
static u64 dll;
static u64 api(Machine *m,Service fn,const char *name,u64 a,u64 b,u64 d,u64 e)
{
    m->cpu.rcx=a;m->cpu.rdx=b;m->cpu.r8=d;m->cpu.r9=e;
    return fn(m,name);
}
#define RUN(f,n,a,b,d,e) api(m,w_##f,#n,a,b,d,e)
#define NAME(n) w_copy(m,#n,sizeof(#n))
#define DLL(n) w_lookup(m,dll,NAME(n))
#define APP(n) w_lookup(m,m->base,NAME(n))

static volatile u8 *outside;
static X64_PART unrelated(X64Cpu *cpu)
{
    cpu->rax=*outside;
}
static void host_boundary(Machine *m)
{
    /* A host AV outside the mapping must reach the outer exception frame. */
    WProgram test=program;
    WEntry part={program.base+0x9000,unrelated};
    test.code=&part;test.ncode=1;test.pages=NULL;
    outside=VirtualAlloc(NULL,4096,MEM_RESERVE,PAGE_NOACCESS);
    assert(outside);
    X64Cpu saved=m->cpu;
    m->p=&test;m->cpu.rip=part.pc;
    int caught=0;
    __try {w_step(m);}
    __except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH){
        caught=1;
    }
    assert(caught && !m->stopped);
    assert(VirtualFree((void *)outside,0,MEM_RELEASE));
    m->p=&program;m->cpu=saved;
}

static void exceptions(Machine *m,u64 buf)
{
    u64 load=DLL(load32),seen=DLL(seen),fn=DLL(veh);
    u64 token=RUN(core,AddVectoredExceptionHandler,1,fn,0,0);
    assert(token && load && seen && GET(load,2)==0x018b);
    PUT(seen+80,8,2);
    m->cpu.rbp=0x8888;m->cpu.rbx=0x9999;m->cpu.ymm[0].q[0]=0x1234;
    assert(w_call(m,load,0,0,0,0)==0x9876 && !m->stopped);
    assert(GET(seen,8)==EXCEPTION_ACCESS_VIOLATION && GET(seen+8,8)==load);
    assert(GET(seen+16,8)==2 && !GET(seen+24,8) && !GET(seen+32,8));
    assert(GET(seen+40,8)==(m->cpu.rsp&~15ull)-40 && GET(seen+48,8)==0x8888);
    assert(GET(seen+56,8)==0x9999 && GET(seen+64,8)==0x1234);
    PUT(seen+80,8,3);
    assert(w_call(m,DLL(quotient),13,0,0,0)==0x9876);
    assert(GET(seen,8)==EXCEPTION_INT_DIVIDE_BY_ZERO && !GET(seen+16,8));

    u64 page=RUN(core,VirtualAlloc,0,8192,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE|PAGE_GUARD);
    assert(page && !w_try_ptr(m,page,1,0));
    PUT(seen+80,8,99);
    u32 length=w_size(m);
    u8 *stage=malloc(length);
    assert(stage && w_checkpoint(m,stage,0));
    w_call(m,DLL(store32),page,55,0,0);
    assert(GET(page,4)==55 && w_restore(m,stage,length));
    free(stage);
    assert(!w_try_ptr(m,page,1,0));
    w_call(m,DLL(store32),page,55,0,0);
    assert(GET(seen,8)==EXCEPTION_GUARD_PAGE && GET(seen+24,8)==1 && GET(seen+32,8)==page);
    assert(GET(page,4)==55 && RUN(core,VirtualQuery,page,buf,48,0)==48);
    assert(GET(buf+36,4)==PAGE_READWRITE && GET(buf+24,8)==4096);
    assert(RUN(core,VirtualProtect,page+4096,4096,PAGE_READONLY,buf));
    assert(GET(buf,4)==(PAGE_READWRITE|PAGE_GUARD));
    assert(RUN(core,VirtualProtect,page,4096,PAGE_READWRITE|PAGE_GUARD,buf));
    assert(w_call(m,load,page,0,0,0)==55 && GET(seen+72,8)==4);
    assert(RUN(core,VirtualAlloc,page+3,50,MEM_RESET,PAGE_READWRITE)==page && GET(page,4)==55);
    PUT(seen+80,8,2);
    w_call(m,DLL(store32),page+4096,22,0,0);
    assert(GET(seen,8)==EXCEPTION_ACCESS_VIOLATION && GET(seen+24,8)==1 && !GET(page+4096,4));
    u64 limit=GET(STACK64+16,8);
    assert(RUN(core,VirtualQuery,limit-1,buf,48,0)==48 && GET(buf+36,4)==(PAGE_READWRITE|PAGE_GUARD));
    u64 store=DLL(store32),committed=w_committed(m);
    MEMORY_BASIC_INFORMATION info;
    u8 *next=m->ram+(limit-8192-ARENA64);
    assert(VirtualQuery(next,&info,sizeof info) && info.State==MEM_RESERVE);
    w_call(m,store,limit-8,67,0,0);
    assert(VirtualQuery(next,&info,sizeof info) && info.State==MEM_COMMIT);
    assert(w_committed(m)==committed+4096);
    assert(GET(limit-8,4)==67 && GET(STACK64+16,8)==limit-4096 && GET(seen+72,8)==5);
    PUT(seen+80,8,0);
    assert(w_call(m,APP(seh),0,0,0,0)==71 && !m->stopped);
    assert(w_call(m,APP(divide),0,0,0,0)==72 && !m->stopped);
    assert(w_call(m,APP(async_catch),0,0,0,0)==73 && !m->stopped);
    assert(GET(seen+72,8)==8 && RUN(core,RemoveVectoredExceptionHandler,token,0,0,0));
    assert(RUN(core,VirtualFree,page,0,MEM_RELEASE,0));
    host_boundary(m);
    /* Real first-chance host AV and guard, with the guest map permitting access. */
    token=RUN(core,AddVectoredExceptionHandler,1,fn,0,0);
    page=RUN(core,VirtualAlloc,0,4096,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);
    DWORD old;
    void *p=M(page,4096);
    assert(VirtualProtect(p,4096,PAGE_NOACCESS,&old));
    PUT(seen+80,8,2);
    assert(w_call(m,load,page,0,0,0)==0x9876 && !m->stopped);
    assert(GET(seen,8)==EXCEPTION_ACCESS_VIOLATION && GET(seen+32,8)==page);
    assert(VirtualProtect(p,4096,PAGE_READWRITE|PAGE_GUARD,&old));
    PUT(seen+80,8,99);
    assert(!w_call(m,load,page,0,0,0));
    assert(GET(seen,8)==EXCEPTION_GUARD_PAGE && GET(seen+32,8)==page);
    PUT(seen+88,8,DLL(worker));
    assert(w_call(m,0x1234,0,0,0,0)==41);
    assert(GET(seen,8)==EXCEPTION_ACCESS_VIOLATION && GET(seen+24,8)==8 && GET(seen+32,8)==0x1234);
    PUT(seen+88,8,0);
    assert(RUN(core,RemoveVectoredExceptionHandler,token,0,0,0));
    assert(RUN(core,VirtualFree,page,0,MEM_RELEASE,0));
}

static X64_PART failing(X64Cpu *cpu){cpu->rax=xread(cpu,0,4);}
static X64_PART landing_pad(X64Cpu *cpu)
{
    Machine *m=cpu->context;
    assert(cpu->rdx==1 && GET(cpu->rax,4)==EXCEPTION_ACCESS_VIOLATION);
    assert(GET(cpu->rax+16,8)==dll+0x1800);
    cpu->rax=74;cpu->rip=xpop(cpu,8);
}
static void gcc_exception(Machine *m)
{
    /* A registered RUNTIME_FUNCTION with an LPStart-relative LSDA.
       The first call-site action selects a null type (catch-all). */
    static const u8 lsda[]={255,3,12,1,4,0,2,16,1,1,0,0,0,0,0};
    u64 row=DLL(seen);
    PUT(row,4,0x1800);PUT(row+4,4,0x1820);PUT(row+8,4,row+16-dll);
    PUT(row+16,4,9);PUT(row+20,4,0x1800);
    memcpy(M(row+24,sizeof lsda),lsda,sizeof lsda);
    assert(RUN(core,RtlAddFunctionTable,row,1,dll,0));
    WProgram test=program;
    WEntry parts[]={{dll+0x1800,failing},{dll+0x1810,landing_pad}};
    test.code=parts;test.ncode=2;test.pages=NULL;
    m->p=&test;
    assert(w_call(m,parts[0].pc,0,0,0,0)==74 && !m->stopped);
    m->p=&program;
    assert(RUN(core,RtlDeleteFunctionTable,row,0,0,0));
}

static void jumps(Machine *m,u64 buf)
{
    assert(w_call(m,APP(callers),buf,buf+64,0,0)==4);
    assert(w_image(m,GET(buf,8))->offset && !w_image(m,GET(buf+8,8))->offset);
    assert(GET(buf+64,4)==(u32)(GET(buf,8)+GET(buf+8,8)));
    u64 ret=GET(buf,8),row=RUN(core,RtlLookupFunctionEntry,ret-1,buf+80,0,0);
    assert(row && GET(buf+80,8)==dll && GET(dll+GET(row+8,4),1)==33);
    u64 ctx=buf+256,sp=m->cpu.rsp-128,frame=buf+96;
    /* The trace function reserves 40 bytes for shadow space and alignment. */
    PUT(sp+40,8,GET(buf+8,8));PUT(ctx+152,8,sp);
    PUT(m->cpu.rsp+40,8,ctx);PUT(m->cpu.rsp+48,8,0);
    PUT(m->cpu.rsp+56,8,frame);PUT(m->cpu.rsp+64,8,0);
    assert(!RUN(core,RtlVirtualUnwind,0,dll,ret-1,row));
    assert(GET(ctx+248,8)==GET(buf+8,8) && GET(ctx+152,8)==sp+48 && GET(frame,8)==sp);
    X64Cpu saved=m->cpu;
    m->cpu.r12=123;m->cpu.ymm[6].q[0]=888;m->cpu.fp.mxcsr=0x3f80;
    PUT(m->cpu.rsp,8,APP(seh));
    assert(!RUN(core,setjmp,buf,0,0,0));
    assert(GET(buf+16,8)==saved.rsp+8 && GET(buf+80,8)==GET(saved.rsp,8));
    m->cpu.r12=0;m->cpu.ymm[6].q[0]=0;m->cpu.fp.mxcsr=0x1f80;
    assert(RUN(core,longjmp,buf,0,0,0)==1 && m->cpu.rsp==saved.rsp+8);
    assert(m->cpu.r12==123 && m->cpu.ymm[6].q[0]==888 && m->cpu.fp.mxcsr==0x3f80);
    m->cpu=saved;
    u64 rec=buf+1600;
    PUT(rec,4,0x80000026u);PUT(rec+24,4,1);PUT(rec+32,8,buf);
    PUT(saved.rsp,8,ret);PUT(saved.rsp+40,8,ctx);
    assert(RUN(core,RtlUnwindEx,saved.rsp+8,0,rec,17)==17);
    assert(m->cpu.r12==123 && m->cpu.rsp==saved.rsp+8 && m->cpu.rip==GET(buf+80,8));
    m->cpu=saved;
    assert(w_call(m,APP(unwind_jump),buf,0,0,0)==19 && !m->stopped);
    assert(GET(DLL(cleanup),4)==1);
}

static void collector(Machine *m,u64 buf)
{
    u64 flag=buf+2000,spin=DLL(spin);
    PUT(flag,4,1);
    u64 h=w_spawn(m,spin,flag),other=w_spawn(m,spin,flag);
    assert(h && other && RUN(core,SuspendThread,BAD64-1,0,0,0)==BAD64);
    for(u32 j=0;j<64;j++){
        assert(w_schedule(m,11)==2 && !GET(h,4));
        assert(!RUN(core,SuspendThread,h,0,0,0));
        PUT(buf+48,4,j%3==0?CONTEXT_ALL:j%3==1?CONTEXT_FULL:CONTEXT_CONTROL|CONTEXT_INTEGER);
        assert(RUN(core,GetThreadContext,h,buf,0,0));
        assert(GET(buf+152,8)==m->d.jobs[0].teb-40 && GET(buf+248,8)>=spin);
        assert(GET(buf+216,8)==j && GET(buf+192,8)==11ull*(j+1));
        assert(GET(buf+128,8)==flag);
        u64 ip=GET(buf+248,8);
        PUT(buf+248,8,0xdeadbeef);
        assert(!RUN(core,SetThreadContext,h,buf,0,0));
        PUT(buf+248,8,ip);PUT(buf+216,8,j+1);
        assert(RUN(core,SetThreadContext,h,buf,0,0));
        if(!j){
            u32 n=w_size(m);
            u8 *state=malloc(n);
            assert(state && w_checkpoint(m,state,0));
            assert(RUN(core,ResumeThread,h,0,0,0)==1 && w_schedule(m,16)==2);
            assert(w_restore(m,state,n));
            free(state);
        }
        assert(RUN(core,SuspendThread,h,0,0,0)==1 && w_schedule(m,32)==1);
        assert(RUN(core,ResumeThread,h,0,0,0)==2 && RUN(core,ResumeThread,h,0,0,0)==1);
    }
    PUT(flag,4,0);w_schedule(m,64);
    assert(GET(h,4) && GET(h+8,4)==1 && GET(other,4) && GET(other+8,4)==1);
    /* A worker collector must keep ownership across one-dispatch grants. */
    m->cpu.r12=123;
    h=w_spawn(m,DLL(collect_main),buf);
    assert(h);
    for(int i=0;i<64 && !GET(h,4);i++){
        w_schedule(m,1);
        assert(!m->main_suspend && !m->stopped);
    }
    assert(GET(h,4) && GET(h+8,4)==1 && m->cpu.r12==187);
    assert(GET(buf+152,8)==m->cpu.rsp && GET(buf+248,8)==m->cpu.rip);
}

static void pool(Machine *m,u64 buf)
{
    u64 counts=DLL(counts),main_counts=APP(counts),notices=DLL(notices),freed=DLL(freed);
    u64 peer=w_module(m,NAME(peer));
    u64 peer_counts=w_lookup(m,peer,NAME(counts)),peer_notices=w_lookup(m,peer,NAME(notices));
    assert(peer && peer!=dll && peer_counts && peer_notices && GET(peer_counts+4,4)==1);
    u64 state=buf+2048,once=state+32;
    u64 slot=RUN(platform,FlsAlloc,DLL(dispose),0,0,0);
    assert(slot && slot<64);
    PUT(state+4,4,slot);PUT(state+8,4,3);
    u64 work=RUN(winapi,CreateThreadpoolWork,DLL(work),state,0,0);
    assert(work);
    for(int i=0;i<3;i++) RUN(winapi,SubmitThreadpoolWork,work,0,0,0);
    assert(RUN(winapi,QueueUserWorkItem,DLL(item),state,0,0));
    assert(RUN(platform,FlsSetValue,slot,state+8,0,0));
    u64 init=DLL(init);
    u32 n=w_size(m);
    u8 *stage=malloc(n),*after=malloc(n),*again=malloc(n);
    assert(stage && after && again && w_checkpoint(m,stage,0));
    for(int j=0;j<2;j++){
        if(j) assert(w_restore(m,stage,n));
        RUN(winapi,WaitForThreadpoolWorkCallbacks,work,0,0,0);
        RUN(winapi,CloseThreadpoolWork,work,0,0,0);
        w_schedule(m,64);
        assert(GET(state,4)==4 && GET(freed,4)==12);
        assert(RUN(platform,FlsFree,slot,0,0,0) && GET(freed,4)==15);
        for(int k=0;k<2;k++){
            PUT(once+8,8,0);
            assert(RUN(platform,InitOnceExecuteOnce,once,init,state,once+8));
            assert(GET(once+8,8)==state && GET(state+12,4)==1);
        }
        for(int k=2;k<=3;k++){
            assert(GET(counts+4ull*k,4)==7 && GET(main_counts+4ull*k,4)==7);
            assert(GET(notices+4ull*k,4)==7);
            assert(GET(peer_counts+4ull*k,4)==7 && GET(peer_notices+4ull*k,4)==7);
        }
        assert(w_size(m)==n && w_checkpoint(m,j?again:after,0));
    }
    assert(!memcmp(after,again,n));
    FILE *out=fopen("state.bin","wb");
    assert(out && fwrite(after,1,n,out)==n && !fclose(out));
    free(again);free(after);free(stage);

    /* Saturation must never call the callback on the submitting thread. */
    work=RUN(winapi,CreateThreadpoolWork,DLL(work),state,0,0);
    assert(work);
    for(int i=0;i<WORKERS64+2;i++) RUN(winapi,SubmitThreadpoolWork,work,0,0,0);
    assert(GET(state,4)==4 && GET(work+16,8)==WORKERS64+3);
    RUN(winapi,WaitForThreadpoolWorkCallbacks,work,1,0,0);
    assert(GET(state,4)==4 && GET(work+16,8)==1);
    for(int i=0;i<WORKERS64+2;i++) RUN(winapi,SubmitThreadpoolWork,work,0,0,0);
    RUN(winapi,WaitForThreadpoolWorkCallbacks,work,0,0,0);
    assert(GET(state,4)==WORKERS64+6 && GET(work+16,8)==1);
    RUN(winapi,CloseThreadpoolWork,work,0,0,0);
}

int main(void)
{
    Machine *m=&machine;
    FILE *file=fopen("image.bin","rb");
    assert(file && w_load_file(m,&program,file,program.base));fclose(file);
    w_boot(m);
    while(m->cpu.rip && !m->stopped) w_step(m);
    assert(m->cpu.rax==37 && !m->stopped);
    m->cpu.rsp-=256;
    dll=w_module(m,NAME(guest));
    assert(dll);
    u64 buf=w_alloc(m,4096);
    exceptions(m,buf);
    gcc_exception(m);
    jumps(m,buf);
    collector(m,buf);
    u64 a=RUN(core,HeapAlloc,1,0,15,0);
    memset(M(a,15),42,15);
    assert(RUN(core,HeapReAlloc,1,0,a,9)==a && RUN(core,HeapSize,1,0,a,0)==9);
    assert(RUN(core,HeapReAlloc,1,HEAP_ZERO_MEMORY,a,16)==a && !GET(a+9,7) && GET(a+8,1)==42);
    u64 b=RUN(core,HeapReAlloc,1,HEAP_ZERO_MEMORY,a,65);
    assert(b && b!=a && !GET(b+57,8) && GET(b+8,1)==42);
    pool(m,buf);
    assert(w_live_open(m,idle));
    for(int i=0;i<8;i++) collector(m,buf);
    w_destroy(m);
    return 0;
}
