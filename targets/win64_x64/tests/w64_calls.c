/* Independent scalar results, plus all architectural bytes against the
   unfused translation at each random fuel boundary. */
#include "w64.h"
#include <windows.h>
#include <assert.h>

extern const WProgram baseline;
int w_tls(Machine *m,u64 a){(void)m;(void)a;return 1;}
void w_notify(Machine *m,u32 a){(void)m;(void)a;}
void w_report(Machine *m){(void)m;}
Service w_hot(const WImport *a){(void)a;return NULL;}
u64 w_security(Machine *m,u32 a){(void)m;(void)a;return 0;}
u64 w_stream_method(Machine *m,u32 a){(void)m;(void)a;return 0;}

static Machine slow,fast;
static void start(Machine *m,u32 count)
{
    X64Cpu *c=&m->cpu;
    c->rip=program.base+0x1000;c->rsp=STACK64;
    c->rax=c->r8=0;c->rcx=count;c->rdx=23;
    for(int r=0;r<32;r++) for(int k=0;k<16;k++) c->ymm[r].d[k]=(u32)(31*r+k);
    w_boot(m);
}
static u64 check(Machine *m,u32 n)
{
    X64Cpu *c=&m->cpu;
    u64 sum=(u64)n*(n+1)/2;
    assert(!c->rip && !c->trap && c->rsp==STACK64-32 && !m->depth);
    assert(c->rax==10*sum+30*n && c->r8==sum && !c->rcx && c->flags==0x46);
    for(u32 k=0;k<16;k++){
        assert(c->ymm[0].d[k]==k+(k<4?10*n*(31+k):0));
        assert(c->ymm[2].d[k]==62+k+(k<4?n*(93+k):0));
    }
    assert(GET(STACK64-48,8)==program.base+0x1016);
    assert(GET(STACK64-56,8)==program.base+0x1108);
    return c->rax^sum^c->ymm[0].q[0]^c->ymm[2].q[0];
}
static u64 timed(Machine *m)
{
    const u32 n=400000;
    LARGE_INTEGER begin,end,hz;
    QueryPerformanceFrequency(&hz);
    start(m,n);
    QueryPerformanceCounter(&begin);
    while(m->cpu.rip) w_advance(m,1024);
    QueryPerformanceCounter(&end);
    printf("%.3f ns/iteration ",1e9*(double)(end.QuadPart-begin.QuadPart)/((double)hz.QuadPart*n));
    return check(m,n);
}
int main(void)
{
    u8 bytes[0x3000];
    FILE *f=fopen("image.bin","rb");
    assert(f && fread(bytes,1,sizeof bytes,f)==sizeof bytes);fclose(f);
    assert(w_load(&slow,&baseline,bytes,baseline.base) && w_load(&fast,&program,bytes,program.base));
    u32 seed=5;
    for(u32 n=1;n<=100;n++){
        start(&slow,n);start(&fast,n);
        while(fast.cpu.rip){
            seed=seed*1664525u+1013904223u;
            u32 fuel=1+(seed>>27),spent=w_advance(&fast,fuel);
            assert(spent && spent<=fuel && !fast.depth);
            while(spent--) w_step(&slow);
            assert(!memcmp(&slow.cpu,&fast.cpu,offsetof(X64Cpu,context)));
            assert(!memcmp(slow.ram+STACK64-ARENA64-128,fast.ram+STACK64-ARENA64-128,128));
        }
        assert(check(&slow,n)==check(&fast,n));
    }
    u64 site=program.base+0x1013,target=program.base+0x1300;
    W64FastIC *slot=w64_site(&fast,site);
    assert(slot->part && slot->site==site && slot->target==target);
    fast.left=1;
    assert(!w64_ic(&fast.cpu,site,IMPORT64) && !w64_ic(&fast.cpu,site,site));
    assert(w64_ic(&fast.cpu,site,program.base+0x1200) && slot->target!=target);
    ++fast.generation;
    fast.image_access[1]=3;
    assert(!w64_ic(&fast.cpu,site,program.base+0x1200));
    fast.image_access[1]=1;
    assert(w64_ic(&fast.cpu,site,target) && slot->generation==fast.generation);
    fast.left=0;
    u64 a=timed(&slow),b=timed(&fast);
    assert(a==b);
    printf("checksum %016llx\n",a);
    w_seal(&fast,1);fast.left=1;
    assert(!w64_ic(&fast.cpu,site,target));
    w_destroy(&slow);w_destroy(&fast);
    return 0;
}
