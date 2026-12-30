#include "present.h"
#include <d3d12.h>
#include <assert.h>
#include "base.h"
#include "w64.h"

static void idle(u32 ms){Sleep(ms);}
GfxState g_gfx;
int g_work_on;
u64 g_work_now[WC_N];
u32 host_pads_read(HostPad pad[HOST_PADS])
{
    pad[0].buttons=HOST_PAD_A;pad[0].x=32;return 1;
}
void host_pad_right_stick(u32 player,s8 *x,s8 *y)
{
    assert(!player);*x=0;*y=-16;
}
static const WImport imports[]={
    {32,"D3D12CreateDevice",w_d3d12},{40,"CreateDXGIFactory1",w_d3d12},
    {48,"xaudio2_9redist#1",w_xaudio2},{56,"dsound#11",w_xaudio2},
    {64,"XInputGetState",w_input},{72,"HidP_GetCaps",w_input},
    {80,"DirectInput8Create",w_input},{88,"WinHttpOpen",w_offline},
    {96,"slInit",w_vendor},{104,"IdnToAscii",w_platform},
    {112,"HeapAlloc",w_core},{120,"HeapFree",w_core},{128,"HeapReAlloc",w_storage},
    {136,"TlsSetValue",w_local},{144,"TlsGetValue",w_local},{152,"GetCurrentThreadId",w_delta},
    {160,"AcquireSRWLockExclusive",w_threads},{168,"ReleaseSRWLockExclusive",w_threads},
    {176,"QueryPerformanceCounter",w_delta},{184,"TlsAlloc",w_local}
};
#define IIDPTR(x) w_copy(m,&IID_##x,16)
#define CALL(i,a,b,c,d) w_call(m,IMPORT64+8*(i),a,b,c,d)
#define METHOD(o,k,b,c,d) w_call(m,GET(GET(o,8)+8*(k),8),o,b,c,d)
static u32 blocks;
static void pcm(Machine *m,const s16 *v,u32 n)
{
    assert(m->d.rate==48000 && n==800);
    if(m->d.frames==1){assert(v[0]==1234 && v[1]==-4321);blocks++;}
}
static void audio(Machine *m)
{
    u64 p=w_alloc(m,256),fmt=p+32,packet=p+64;
    assert(CALL(3,0,p,0,0)==0x88780078 && !GET(p,8));
    assert(!CALL(2,p,0,1,0));
    u64 engine=GET(p,8);
    assert(!METHOD(engine,7,p+8,2,48000));
    PUT(fmt,2,1);PUT(fmt+2,2,2);PUT(fmt+4,4,48000);PUT(fmt+12,2,4);PUT(fmt+14,2,16);
    assert(!METHOD(engine,5,p+16,fmt,0));
    u64 voice=GET(p+16,8);
    PUT(packet+4,4,4);PUT(packet+8,8,p+128);PUT(packet+36,8,0x1234);
    PUT(p+128,2,1234);PUT(p+130,2,(u16)-4321);
    assert(!METHOD(voice,21,packet,0,0));
    assert(!METHOD(voice,25,p+144,0,0) && GET(p+144,8)==0x1234 && GET(p+152,4)==1);
    assert(!METHOD(voice,19,0,0,0));m->output=pcm;
}
static void services(Machine *m)
{
    u64 p=w_alloc(m,128);
    assert(!CALL(4,0,p,0,0) && GET(p+4,2)==0x1000 && GET(p+8,2)==8192 && GET(p+14,2)==4096);
    assert(CALL(4,1,p,0,0)==1167);
    assert(CALL(5,0,0,0,0)==0xc0110001);
    PUT(p,4,0xbf798031);
    assert(!CALL(6,0,0x800,p,p+16) && METHOD(GET(p+16,8),4,0,0,0)==0x80070057);
    assert(!CALL(7,0,0,0,0) && GET(m->d.scratch+48,4)==12029);
    assert(CALL(8,0,0,0,0)!=0);
    u64 text=w_copy(m,L"Example",16);
    PUT(m->cpu.rsp,8,32);
    assert(CALL(9,0,text,7,p)==7 && !memcmp(R(p,14),L"Example",14));
    PUT(m->cpu.rsp,8,0);
}
static void submit(Machine *m,u64 queue,u64 list,u64 p,u64 color)
{
    assert(!METHOD(list,48,GET(p+80,8),color,0));
    assert(!METHOD(list,9,0,0,0));
    assert(!METHOD(queue,10,1,p+48,0));
}
#include "rewind64.h"
#define RECORD_PC 0x140000300ull
/* A restartable guest part, with an actual command-list dispatch between
   every pair of visits. First append and storage growth require the owner. */
static X64_PART recorder(X64Cpu *cpu)
{
    if(!cpu->r12) cpu->r12=cpu->rcx;
    if(++cpu->r13>512){cpu->rax=cpu->r13;cpu->rip=xpop(cpu,8);return;}
    cpu->rcx=cpu->r12;cpu->rdx=D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    xpush(cpu,RECORD_PC,8);
    cpu->rip=DX12PROC+20*8;
}
#define MIX_PC (RECORD_PC+8)
enum { ROUNDS=16384 };
/* A guest continuation for each real IAT / vtable dispatch. State stays
   in guest registers and RAM so a checkpoint may interrupt any call. */
static X64_PART mixed(X64Cpu *cpu)
{
    Machine *m=cpu->context;
    if(!cpu->r12){cpu->r12=cpu->rcx;cpu->rsp-=48;}
    u64 p=cpu->r12,list=GET(p,8),alloc=GET(p+8,8),tls=GET(p+16,8);
    u64 pc=0,a=0,b=0,c=0,d=0;
    switch(cpu->r13++){
    case 0:pc=IMPORT64+15*8;break;
    case 1:assert(cpu->rax==(u32)m->working+1);a=tls;b=p;pc=IMPORT64+13*8;break;
    case 2:assert(cpu->rax);a=alloc;pc=GET(GET(a,8)+8*8,8);break;
    case 3:assert(!cpu->rax);a=list;b=alloc;pc=GET(GET(a,8)+10*8,8);break;
    case 4:assert(!cpu->rax);a=1;c=57;pc=IMPORT64+10*8;break;
    case 5:assert(cpu->rax && !GET(cpu->rax,8));PUT(cpu->rax,8,p);
        a=1;c=cpu->rax;d=cpu->r14&1?64:128;pc=IMPORT64+12*8;break;
    case 6:cpu->r15=cpu->rax;assert(cpu->r15 && GET(cpu->r15,8)==p);
        a=p+32;pc=IMPORT64+16*8;break;
    case 7:a=tls;pc=IMPORT64+14*8;break;
    case 8:assert(cpu->rax==p);a=p+40;pc=IMPORT64+18*8;break;
    case 9:assert(cpu->rax && GET(p+40,8)>cpu->rbx);cpu->rbx=GET(p+40,8);
        a=p+32;pc=IMPORT64+17*8;break;
    case 10:a=1;c=cpu->r15;pc=IMPORT64+11*8;break;
    case 11:assert(cpu->rax);a=list;b=D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
        pc=GET(GET(a,8)+20*8,8);if(++cpu->r14<ROUNDS) cpu->r13=4;break;
    case 12:PUT(cpu->rsp+32,8,0);a=list;b=GET(p+24,8);c=p+64;pc=GET(GET(a,8)+48*8,8);break;
    case 13:assert(!cpu->rax);a=list;pc=GET(GET(a,8)+9*8,8);break;
    default:assert(!cpu->rax);cpu->rax=cpu->r14;cpu->rsp+=48;cpu->rip=xpop(cpu,8);return;
    }
    cpu->rcx=a;cpu->rdx=b;cpu->r8=c;cpu->r9=d;
    xpush(cpu,MIX_PC,8);cpu->rip=pc;
}
static void mixed_lists(Machine *m,u64 device,u64 queue,u64 chain,u64 rtv,int live)
{
    u64 jobs[4],lists=w_alloc(m,32),tls=CALL(19,0,0,0,0);
    if(live) assert(w_live_open(m,idle));
    for(int j=0;j<4;j++){
        u64 p=w_alloc(m,128);
        assert(!METHOD(device,9,0,IIDPTR(ID3D12CommandAllocator),p+8));
        PUT(m->cpu.rsp,8,0);
        PUT(m->cpu.rsp+8,8,IIDPTR(ID3D12GraphicsCommandList));PUT(m->cpu.rsp+16,8,p);
        assert(!METHOD(device,12,0,0,GET(p+8,8)));
        assert(!METHOD(GET(p,8),9,0,0,0));
        /* Reset changes the parent and drops its last reference at join. */
        assert(METHOD(GET(p+8,8),2,0,0,0)==1);
        assert(!METHOD(device,9,0,IIDPTR(ID3D12CommandAllocator),p+8));
        PUT(lists+8*j,8,GET(p,8));PUT(p+16,8,tls);PUT(p+24,8,rtv);
        PUT(p+64+(j%3)*4,4,0x3f800000);PUT(p+76,4,0x3f800000);
        jobs[j]=w_spawn(m,MIX_PC,p);assert(jobs[j]);
    }
    /* All four continuations are parked. Serialize the same starting
       point in both modes, then restore it before timing the workers. */
    u64 start_size=w_size64(m);
    u8 *start=malloc(start_size);
    assert(start && w_checkpoint(m,start,0));
    FILE *file=NULL;
    assert(!fopen_s(&file,"mixed.bin","wb") && fwrite(start,start_size,1,file)==1 && !fclose(file));
    assert(w_restore(m,start,start_size));
    free(start);
    LARGE_INTEGER begin,end,hz;
    QueryPerformanceFrequency(&hz);QueryPerformanceCounter(&begin);
    for(int i=0;i<ROUNDS*16;i++){
        int done=1;
        for(int j=0;j<4;j++) done&=(int)GET(jobs[j],4);
        if(done) break;
        w_schedule(m,8192);
    }
    QueryPerformanceCounter(&end);
    for(int j=0;j<4;j++) assert(GET(jobs[j],4) && GET(jobs[j]+8,8)==ROUNDS);
    u64 size=w_size64(m);
    u8 *before=malloc(size),*after=malloc(size);
    assert(before && after && w_checkpoint(m,before,0));
    for(int pass=0;pass<2;pass++){
        assert(!METHOD(queue,10,4,lists,0) && !METHOD(chain,8,0,0,0));
        for(u32 j=0;j<31*24;j++) assert(GET(m->d.framebuffer+4*j,4)==0xffff0000);
        /* Restore and resubmit the closed lists under the other scheduler.
           The complete post-work checkpoint must survive either direction. */
        if(!pass){
            if(live) m->live->close(m);
            else assert(w_live_open(m,idle));
        }
        assert(w_restore(m,before,size) && w_size64(m)==size && w_checkpoint(m,after,0));
        assert(!memcmp(before,after,size));
    }
    free(before);free(after);
    printf("mixed %s %.9f pixels=744 checkpoint=%llu\n",live?"on":"off",
           (double)(end.QuadPart-begin.QuadPart)/(double)hz.QuadPart,size);
}
/* Resolve late-bound calls through the same lane table. A waiter must
   publish its key and last error in a single grant, even with no owner
   service pass in between. Resume once from each side of a rewind. */
#define PARK_PC (MIX_PC+8)
#define WAKE_PC (PARK_PC+8)
static const WDynamic late[]={
    {"kernel32","SetLastError",w_core},{"kernel32","GetLastError",w_core},
    {"kernel32","FlsSetValue",w_local},{"kernel32","FlsGetValue",w_local},
    {"kernel32","WaitOnAddress",w_threads},{"kernel32","WakeByAddressSingle",w_threads},
    {"kernel32","WakeByAddressAll",w_threads},{"kernel32","AcquireSRWLockShared",w_threads},
    {"kernel32","ReleaseSRWLockShared",w_threads},{"kernel32","EnterCriticalSection",w_threads},
    {"kernel32","TryEnterCriticalSection",w_threads},{"kernel32","LeaveCriticalSection",w_threads},
    {"kernel32","AcquireSRWLockExclusive",w_threads},{"kernel32","TryAcquireSRWLockShared",w_threads},
    {"kernel32","ReleaseSRWLockExclusive",w_threads},{NULL,NULL,NULL}
};
static X64_PART sleeper(X64Cpu *cpu)
{
    Machine *m=cpu->context;
    if(!cpu->r12) cpu->r12=cpu->rcx;
    u64 p=cpu->r12,id=(u32)m->working+1;
    u32 call=0;
    cpu->rcx=p;
    switch(cpu->r13++){
    case 0:call=2;cpu->rcx=GET(p+16,8);cpu->rdx=id;break;
    case 1:assert(cpu->rax);cpu->rcx=id;break;
    case 2:call=4;cpu->rdx=p+8;cpu->r8=8;cpu->r9=INFINITE;break;
    case 3:assert(cpu->rax);call=1;break;
    case 4:assert(cpu->rax==id);call=3;cpu->rcx=GET(p+16,8);break;
    case 5:assert(cpu->rax==id);call=1;break;
    case 6:assert(!cpu->rax);call=7;cpu->rcx=p+32;break;
    case 7:call=8;cpu->rcx=p+32;break;
    case 8:call=9;cpu->rcx=p+48;break;
    case 9:assert(cpu->rax);call=10;cpu->rcx=p+48;break;
    case 10:assert(cpu->rax && GET(p+60,4)==2);call=11;cpu->rcx=p+48;break;
    case 11:assert(GET(p+64,8)==id);PUT(p+88,8,GET(p+88,8)+1);call=11;cpu->rcx=p+48;break;
    case 12:call=12;cpu->rcx=p+32;break;
    case 13:assert(cpu->rax);call=13;cpu->rcx=p+32;break;
    case 14:assert(!cpu->rax);PUT(p+96,8,GET(p+96,8)+1);call=14;cpu->rcx=p+32;break;
    default:cpu->rax=id;cpu->rip=xpop(cpu,8);return;
    }
    xpush(cpu,PARK_PC,8);cpu->rip=LATE64+8*call;
}
static X64_PART wake(X64Cpu *cpu)
{
    if(cpu->r12){cpu->rip=xpop(cpu,8);return;}
    cpu->r12=1;
    xpush(cpu,WAKE_PC,8);cpu->rip=LATE64+(cpu->rcx&1?6:5)*8;
    cpu->rcx&=~1ull;
}
static void address_rewind(Machine *m)
{
    u64 p=w_alloc(m,112),jobs[4];
    PUT(p+56,4,(u32)-1);
    m->cpu.rcx=0;
    PUT(p+16,8,w_local(m,"FlsAlloc"));
    assert(GET(p+16,8)<64);
    for(int i=0;i<4;i++){jobs[i]=w_spawn(m,PARK_PC,p);assert(jobs[i]);}
    w_schedule(m,64);
    for(int i=1;i<=4;i++) assert(m->d.waits[i].key==p && m->d.jobs[i-1].error==(u32)i+1);
    u64 n=w_size64(m);
    u8 *point=malloc(n),*copy=malloc(n);
    assert(point && copy && w_checkpoint(m,point,0));
    for(int pass=0;pass<2;pass++){
        if(pass){
            assert(w_restore(m,point,n) && w_size64(m)==n && w_checkpoint(m,copy,0));
            assert(!memcmp(point,copy,n));
        }
        assert(w_spawn(m,WAKE_PC,p));
        w_schedule(m,64);
        int signaled=0;
        for(int i=1;i<=4;i++) signaled+=(int)m->d.waits[i].signaled;
        assert(signaled==1 && w_spawn(m,WAKE_PC,p+1));
        w_schedule(m,64);
        /* Force the other three to hold recursive CS and exclusive SRW
           ownership over grant boundaries while their peers contend. */
        for(int step=0;step<96;step++) if(!w_schedule(m,2)) break;
        for(int i=0;i<4;i++) assert(GET(jobs[i],4) && GET(jobs[i]+8,8)==(u32)i+2);
        assert(!GET(p+32,8) && !GET(p+64,8) && GET(p+88,8)==4 && GET(p+96,8)==4);
    }
    free(point);free(copy);
}
static void parallel_lists(Machine *m,u64 device)
{
    u64 p=w_alloc(m,512),jobs[4]={0};
    assert(w_live_open(m,idle));
    for(int j=0;j<4;j++){
        assert(!METHOD(device,9,0,IIDPTR(ID3D12CommandAllocator),p));
        PUT(m->cpu.rsp,8,0);
        PUT(m->cpu.rsp+8,8,IIDPTR(ID3D12GraphicsCommandList));PUT(m->cpu.rsp+16,8,p+8);
        assert(!METHOD(device,12,0,0,GET(p,8)));
        jobs[j]=w_spawn(m,RECORD_PC,GET(p+8,8));
        assert(jobs[j]);
    }
    WHistory history={0};
    for(int n=0;n<8;n++){
        w_schedule(m,16);
        WPoint *point=w_point_capture(m,&history);
        assert(point && history.stage);
        u8 *saved=malloc(point->length);assert(saved);
        memcpy(saved,history.stage,point->length);
        w_schedule(m,16);
        WPoint *next=w_point_capture(m,&history);assert(next);
        assert(w_point_restore(m,&history,point));
        assert(w_size64(m)==point->length && w_checkpoint(m,history.stage,0));
        assert(!memcmp(saved,history.stage,point->length));
        free(saved);
        w_point_release(&history,next);w_point_release(&history,point);
    }
    assert(!history.bytes);w_history_clear(&history);
    for(int n=0;n<96;n++){
        int done=1;
        for(int j=0;j<4;j++) done&=(int)GET(jobs[j],4);
        if(done) break;
        w_schedule(m,128);
    }
    for(int j=0;j<4;j++) assert(GET(jobs[j],4) && GET(jobs[j]+8,8)==513);
}
static void render(Machine *m,int mode)
{
    u64 p=w_alloc(m,512),desc=p+128,color=p+256;
    assert(!CALL(1,IIDPTR(IDXGIFactory4),p,0,0));
    u64 factory=GET(p,8);
    assert(!METHOD(factory,27,IIDPTR(IDXGIAdapter),p+8,0));
    assert(CALL(0,GET(p+8,8),0xb000,IIDPTR(IDXGIAdapter),p+16)==0x80004002);
    assert(!CALL(0,GET(p+8,8),0xb000,IIDPTR(ID3D12Device),p+16));
    u64 device=GET(p+16,8);
    assert(!METHOD(device,0,IIDPTR(IUnknown),p+96,0) && GET(p+96,8)==device);
    assert(METHOD(device,2,0,0,0)==1);
    assert(!METHOD(device,8,desc,IIDPTR(ID3D12CommandQueue),p+24));
    u64 queue=GET(p+24,8);
    assert(!METHOD(device,9,0,IIDPTR(ID3D12CommandAllocator),p+32));
    u64 alloc=GET(p+32,8);
    PUT(desc,4,31);PUT(desc+4,4,24);PUT(desc+16,4,28);PUT(desc+28,4,1);PUT(desc+36,4,1);
    assert(!METHOD(factory,10,queue,desc,p+40));
    u64 chain=GET(p+40,8);
    /* w_call emits 32 bytes of shadow space followed by these stack arguments. */
    PUT(m->cpu.rsp+8,8,IIDPTR(ID3D12GraphicsCommandList));PUT(m->cpu.rsp+16,8,p+48);
    assert(!METHOD(device,12,0,0,alloc));
    u64 list=GET(p+48,8);
    assert(!METHOD(chain,9,0,IIDPTR(ID3D12Resource),p+56));
    PUT(desc,4,2);PUT(desc+4,4,1);
    assert(!METHOD(device,14,desc,IIDPTR(ID3D12DescriptorHeap),p+64));
    assert(METHOD(GET(p+64,8),9,p+80,0,0)==p+80);
    assert(!METHOD(device,20,GET(p+56,8),0,GET(p+80,8)));
    PUT(color,4,0x3f800000);PUT(color+12,4,0x3f800000);
    submit(m,queue,list,p,color);
    u8 *snapshot=malloc(w_size(m));assert(snapshot);
    w_snapshot(m,snapshot,0);
    for(int i=0;i<2;i++){
        assert(!METHOD(chain,8,0,0,0));
        assert(m->posted && m->d.frames==1 && m->d.draws==1);
        for(u32 j=0;j<31*24;j++) assert(GET(m->d.framebuffer+4*j,4)==0xffff0000);
        assert(!METHOD(alloc,8,0,0,0) && !METHOD(list,10,alloc,0,0));
        PUT(color,4,0);PUT(color+8,4,0x3f800000);
        submit(m,queue,list,p,color);
        assert(!METHOD(chain,8,0,0,0) && GET(m->d.framebuffer,4)==0xff0000ff);
        w_snapshot(m,snapshot,1);assert(!m->cpu.trap && m->gpu);
    }
    free(snapshot);
    if(mode>=0) mixed_lists(m,device,queue,chain,GET(p+80,8),mode);
    else {parallel_lists(m,device);address_rewind(m);}
}
int main(int argc,char **argv)
{
    static const WEntry parts[]={{RECORD_PC,recorder},{MIX_PC,mixed},{PARK_PC,sleeper},{WAKE_PC,wake}};
    WProgram prog={0};prog.code=parts;prog.ncode=4;prog.late=late;prog.space_gib=1;
    prog.base=0x140000000ull;prog.imports=imports;prog.count=sizeof imports/sizeof *imports;prog.length=4096;
    u8 bytes[4096]={0};
    Machine vm,*m=&vm;
    assert(w_load(m,&prog,bytes,prog.base));
    m->cpu.rsp-=256;
    assert(SUCCEEDED(D3D11CreateDevice(NULL,D3D_DRIVER_TYPE_WARP,NULL,0,NULL,0,
           D3D11_SDK_VERSION,&g_gfx.dev,NULL,&g_gfx.ctx)));
    services(m);audio(m);render(m,argc>1?w_live_option(argc,argv):-1);
    ID3D11DeviceContext_Release(g_gfx.ctx);ID3D11Device_Release(g_gfx.dev);
    assert(blocks==(argc>1?4u:2u));
    w_destroy(m);return 0;
}
