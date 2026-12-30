#include "session_priv.h"
#include "w64.h"
#include <assert.h>
#include <windows.h>
static void idle(u32 ms){Sleep(ms);}
static Machine machine;
static int recording;
int g_scrub_replaying;
int np_silent(void){return 0;}
int input_live(void){return 0;}
void session_preview_from(const SessionCursor *s){(void)s;abort();}
int port_options_pick(int tag,int index){(void)tag;(void)index;abort();}
int console_lockstep_time(HostTime *tm){(void)tm;abort();}
int rewind_enabled(void){return 0;}
void rewind_preview_fail(const char *why){(void)why;abort();}
void port_log(const char *fmt,...){(void)fmt;}
void qa_trace_pad(HostPad *pad,u32 vb){(void)pad;(void)vb;}
int console_lockstep_pad(HostPad *pad){(void)pad;return 0;}
s32 console_lockstep_timer(s32 live){return live;}
u32 port_vblank_count(void){return machine.d.frames;}
void session_preview_cursor(SessionCursor *c,s32 timer,const HostPad *pad)
{
    (void)c;(void)timer;(void)pad;abort();
}
s32 session_timer(s32 live);
static void session_check(Machine *m)
{
    assert(!m->live);
    for(u32 i=0;i<35;i++){
        HostPad pad={0};
        m->d.frames=i+1;
        if(!g_session_replay) pad.buttons=1u<<(i%12);
        session_pad(&pad);
        assert(pad.buttons==(1u<<(i%12)));
        m->d.buttons=pad.buttons;
        m->d.ms=(u32)session_timer(g_session_replay?-1:(s32)(17*i));
        assert(m->d.ms==17*i);
        w_event(m,i,1);
        w_schedule(m,64);
    }
    assert(session_write("played.rec","Win64 synthetic"));
    u32 bytes=w_size(m);
    u8 *ref=malloc(bytes),*copy=malloc(bytes);
    assert(ref && copy && w_checkpoint(m,ref,0));
    m->d.frames++;m->d.ms=0;
    assert(w_restore(m,ref,bytes) && w_checkpoint(m,copy,0) && !memcmp(ref,copy,bytes));
    FILE *f=fopen("parked.bin","wb");
    assert(f && fwrite(copy,bytes,1,f)==1 && !fclose(f));
    free(ref);free(copy);
}
static u64 api(Machine *m,Service fn,const char *name,u64 a,u64 b,u64 d,u64 e)
{
    m->cpu.rcx=a;m->cpu.rdx=b;m->cpu.r8=d;m->cpu.r9=e;
    return fn(m,name);
}
#define RUN(f,n,a,b,d,e) api(m,w_##f,#n,a,b,d,e)
static void modes(void)
{
    char *args[]={"fixture","--mt-live","on","--record"};
    assert(w_live_option(1,args)==1 && w_live_option(2,args)==-1);
    assert(w_live_option(3,args)==1 && w_live_option(4,args)==0);
    args[3]="--replay";assert(!w_live_option(4,args));
    args[3]="--w64-trace";assert(!w_live_option(4,args));
    args[1]="--record";args[2]="--mt-live";args[3]="on";assert(!w_live_option(4,args));
    args[1]="--headless";assert(!w_live_option(2,args) && w_live_option(4,args)==1);
    args[3]="off";assert(!w_live_option(4,args));
}
static void bench(Machine *m)
{
    u64 p=w_alloc(m,40+4096*4),handles=w_alloc(m,32);
    u64 fn=w_lookup(m,m->base,w_copy(m,"run",4)),pool=w_lookup(m,m->base,w_copy(m,"pool",5));
    u64 work=RUN(winapi,CreateThreadpoolWork,pool,p,0,0);
    u64 gate=RUN(core,CreateEventA,0,1,0,0);
    PUT(p,8,gate);PUT(p+24,4,RUN(local,TlsAlloc,0,0,0,0));
    assert(fn && work && gate && GET(p+24,4)<64);
    for(int j=0;j<3;j++){
        PUT(m->cpu.rsp+40,8,0);PUT(m->cpu.rsp+48,8,0);
        u64 h=api(m,w_core,j?"CreateThread":"_beginthreadex",0,0,fn,p);
        assert(h);PUT(handles+8*j,8,h);
    }
    RUN(winapi,SubmitThreadpoolWork,work,0,0,0);
    for(int j=0;j<64 && GET(p+28,4)!=4;j++) w_schedule(m,128);
    assert(GET(p+28,4)==4 && !GET(p+20,4));
    assert(RUN(core,SetEvent,gate,0,0,0));
    for(int j=0;j<12;j++) w_schedule(m,128);
    for(int j=1;j<=4;j++) assert(m->d.waits[j].key==p+16);
    assert(!GET(p+20,4));
    if(recording) session_check(m);
    LARGE_INTEGER a,b,f;
    QueryPerformanceFrequency(&f);QueryPerformanceCounter(&a);
    PUT(p+16,4,1);RUN(threads,WakeByAddressAll,p+16,0,0,0);
    while(!m->stopped && GET(p+32,4)<4) w_schedule(m,65536);
    assert(!m->stopped);
    assert(!RUN(extra,WaitForMultipleObjects,3,handles,1,INFINITE));
    RUN(winapi,WaitForThreadpoolWorkCallbacks,work,0,0,0);
    QueryPerformanceCounter(&b);
    printf("%.6f ",(double)(b.QuadPart-a.QuadPart)/f.QuadPart);
    assert(!GET(p+36,4) && GET(p+20,4)==4100);
    for(int j=0;j<3;j++) assert(GET(GET(handles+8*j,8)+8,4)==(u32)j+2);
    for(u32 j=0;j<4096;j++){
        u32 x=j+1;
        for(int k=0;k<8192;k++){x^=x<<13;x^=x>>17;x^=x<<5;}
        assert(GET(p+40+4*j,4)==x);
    }
    FILE *out=fopen("result.bin","wb");
    assert(out && fwrite(R(p+40,16384),1,16384,out)==16384 && !fclose(out));
    RUN(winapi,CloseThreadpoolWork,work,0,0,0);
}
static void contention(Machine *m)
{
    u64 p=w_alloc(m,128),cs=p+48,fn=w_lookup(m,m->base,w_copy(m,"sync",5));
    u64 mutex=RUN(extra,CreateMutexW,0,0,0,0),sem=RUN(extra,CreateSemaphoreW,0,0,4,0);
    assert(mutex && sem && fn);
    PUT(p+24,8,mutex);PUT(p+32,8,sem);
    RUN(threads,InitializeCriticalSection,cs,0,0,0);
    u64 jobs[4];
    for(int j=0;j<4;j++){jobs[j]=w_spawn(m,fn,p);assert(jobs[j]);}
    for(int n=0;n<64 && GET(p+88,4)<4;n++) w_schedule(m,128);
    assert(GET(p+88,4)==4);
    RUN(threads,EnterCriticalSection,cs,0,0,0);
    PUT(p+92,4,1);
    RUN(threads,WakeAllConditionVariable,p+40,0,0,0);
    RUN(threads,LeaveCriticalSection,cs,0,0,0);
    for(int j=0;j<4;j++) assert(!RUN(extra,WaitForSingleObject,sem,5000,0,0));
    for(int j=0;j<4;j++){
        assert(!RUN(extra,WaitForSingleObject,jobs[j],5000,0,0));
        assert(GET(jobs[j]+8,4)==1);
    }
    assert(GET(p,8)==40000 && GET(p+8,8)==120000);
    assert(GET(p+16,4)==40000 && GET(p+20,4)==40000 && GET(p+96,4)==4);
    assert(RUN(extra,WaitForSingleObject,sem,2,0,0)==WAIT_TIMEOUT);
}
static void callbacks(Machine *m)
{
    u64 p=w_alloc(m,32);
    PUT(p+8,8,RUN(core,CreateEventA,0,1,0,0));
    u64 a=w_spawn(m,w_lookup(m,m->base,w_copy(m,"enter",6)),p);
    u64 b=w_spawn(m,w_lookup(m,m->base,w_copy(m,"notify",7)),p);
    assert(a && b && !RUN(extra,WaitForSingleObject,a,5000,0,0));
    assert(!RUN(extra,WaitForSingleObject,b,5000,0,0));
    assert(GET(a+8,4)==1 && GET(b+8,4)==1 && GET(p,8)==2);
    u64 fn=w_lookup(m,m->base,w_copy(m,"accumulate",11)),h=w_spawn(m,fn,p);
    assert(fn && h && w_call(m,fn,p,0,0,0)==42);
    assert(!RUN(extra,WaitForSingleObject,h,5000,0,0));
    assert(GET(h+8,4)==42 && GET(p+20,4)==24000);
}
int main(int argc,char **argv)
{
    modes();
    Machine *m=&machine;
    if(argc==5){
        assert(session_option(argv[3],argv[4])==2);
        assert(g_session_replay==!strcmp(argv[3],"--replay"));
        recording=1;
    }
    for(int trial=0;trial<(recording?1:3);trial++){
        FILE *file=fopen("image.bin","rb");
        assert(file && w_load_file(m,&program,file,program.base));fclose(file);
        if(w_live_option(argc,argv)) assert(w_live_open(m,idle));
        w_boot(m);m->cpu.rsp-=128;
        bench(m);
        if(!trial) contention(m);
        if(!trial && m->live) callbacks(m);
        w_destroy(m);
    }
    puts("");return 0;
}
