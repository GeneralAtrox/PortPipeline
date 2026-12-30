/* Execute the exact lifted bytes in a Win64 unwindable procedure. Only
   arithmetic flags can be supplied by the corpus. No guest pointers escape. */
#include <windows.h>
#include <stdio.h>
struct X64Cpu;
static unsigned char *mapped(struct X64Cpu *,unsigned long long,unsigned,int);
#define X64_VIEW_PTR(v,a,n,wr) mapped((v)->cpu,a,n,wr)
#include "x64_cpu.h"

typedef struct State {
    u64 r[4],vec[3][4],flags,pad,ram[16];
} State;
_Static_assert(offsetof(State,ram)+64==208,"MASM scratch base");
enum { SIMD, SCALAR, SHIFT, DIVIDE, INDEX, COMPARE, BMI };
typedef struct Case {
    const char *label;
    void (*native)(State *);
    void (*plain)(X64Cpu *),(*frame)(X64Cpu *);
    unsigned mode,width,mask,count;
} Case;

static u8 *mapped(X64Cpu *c,u64 a,u32 n,int write)
{
    (void)write;
    if(n>128 || a>128-n) abort();
    return (u8 *)c->context+a;
}

static inline X64View x64_view(X64Cpu *c){X64View v={0};v.cpu=c;return v;}
#include "cases.inc"

static const u64 values[]={
    0,1,UINT64_MAX,0x7f,0x80,0xff,0x7fff,0x8000,0xffff,0x7fffffff,0x80000000,0xffffffff,
    INT64_MAX,0x8000000000000000,0x8000800080008000,0x7fff7fff7fff7fff,0x8080808080808080,
    0x7f7f7f7f7f7f7f7f,0x0123456789abcdef,0xfedcba9876543210,0x0804,0xff01,0x203f,
    2,7,8,9,15,16,17,18,31,32,33,63,64,65,255
};
static const int indices[]={-257,-129,-128,-65,-64,-63,-33,-32,-17,-16,-9,-1,0,1,15,16,31,32,63,64,255};
static const unsigned flags[]={0,STATUS,CF,PF,AF,ZF,SF,OF,CF|OF,PF|AF|ZF|SF};
enum { N=sizeof values/sizeof *values };
static unsigned checks,errors,faults;
static X64Cpu cpu;
static int exact_shifts;

#include "oracle_profile.h"

static unsigned status_mask(const Case *op,const State *in)
{
    if(op->mode!=SHIFT) return op->mask;
    unsigned n=(op->count==256?(unsigned)in->r[1]:op->count)&(op->width==64?63u:31u);
    if(exact_shifts || !n) return STATUS;
    unsigned mask=op->label[0]=='r'?STATUS:STATUS&~AF;
    return n==1?mask:mask&~OF;
}

static __declspec(noinline) int native_run(const Case *op,State *ref)
{
    __try {
        op->native(ref);
        return 0;
    } __except(GetExceptionCode()==EXCEPTION_INT_DIVIDE_BY_ZERO ||
               GetExceptionCode()==EXCEPTION_INT_OVERFLOW ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        return 1;
    }
}

static void check(const Case *op,const State *in,unsigned *reported)
{
    __declspec(align(16)) State ref=*in;
    int fault=native_run(op,&ref);
    if(fault && op->mode!=DIVIDE) abort();
    faults+=(unsigned)fault;
    for(int side=0;side<2;side++){
        __declspec(align(16)) u64 ram[16];
        memcpy(ram,in->ram,sizeof ram);
        cpu.context=ram;
        cpu.flags=(u32)in->flags;
        cpu.rip=0xdead; /* #DE must supply the actual fault PC. */
        cpu.trap=0;
        cpu.r8=64;
        memcpy(cpu.r,in->r,sizeof in->r);
        for(unsigned j=0;j<3;j++) memcpy(cpu.ymm[j].b,in->vec[j],32);
        (side?op->frame:op->plain)(&cpu);
        unsigned diff=(cpu.flags^(u32)ref.flags)&(fault?STATUS:status_mask(op,in));
        int wrong=diff || cpu.trap!=(unsigned)fault || (fault && cpu.rip!=0x1000)
            || cpu.r8!=64 || memcmp(cpu.r,ref.r,sizeof ref.r) || memcmp(ram,ref.ram,sizeof ram);
        for(unsigned j=0;j<3;j++) wrong|=!!memcmp(cpu.ymm[j].b,ref.vec[j],32);
        checks++;
        if(wrong){
            errors++;
            if((*reported)++==0)
                printf("%s side %d input %llx %llx %llx f%x expected %llx %llx %llx f%x trap%d "
                       "got %llx %llx %llx f%x trap%u delta%x\n",op->label,side,
                       in->r[0],in->r[1],in->r[2],(unsigned)in->flags,
                       ref.r[0],ref.r[1],ref.r[2],(unsigned)ref.flags&STATUS,fault,
                       cpu.rax,cpu.rcx,cpu.rdx,cpu.flags&STATUS,cpu.trap,diff);
        }
    }
}

int main(void)
{
    exact_shifts=pin_profile();
    puts(exact_shifts?"Intel P-core, exact shift status":"Architectural shift status");
    x64_init(&cpu);
    cpu.map=mapped;
    for(unsigned k=0;k<sizeof cases/sizeof *cases;k++){
        const Case *op=&cases[k];
        unsigned reported=0, count=op->mode==INDEX ? sizeof indices/sizeof *indices : N;
        for(unsigned a=0;a<N;a++) for(unsigned b=0;b<count;b++){
            State in={0};
            in.r[0]=values[a];
            in.r[1]=op->mode==INDEX ? (u64)(s64)indices[b] : values[b];
            in.r[2]=values[(a+2*b+7)%N];
            in.r[3]=values[a];
            for(unsigned j=0;j<16;j++) in.ram[j]=values[(a+7*j)%N];
            for(unsigned f=0;f<sizeof flags/sizeof *flags;f++){
                in.flags=flags[f]|2;
                if(op->mode==SIMD){
                    for(unsigned j=0;j<3;j++) for(unsigned l=0;l<4;l++){
                        unsigned x=j==0?a:j==1?b:(a+b)%N;
                        if(f&1) x=j==0?(a+b)%N:j==1?a:b;
                        in.vec[j][l]=values[(x+(f>=2?7*l:0))%N];
                    }
                } else if(op->mode==BMI){
                    in.r[2]=values[a];
                    in.r[3]=values[b];
                } else if(op->mode==INDEX && op->width<64){
                    in.r[1]=(in.r[1]&xb_lmask(op->width))|(values[f]&~xb_lmask(op->width));
                } else if(op->mode==DIVIDE){
                    unsigned w=op->width;
                    u64 hi=f<2?0:f<4?UINT64_MAX:f<6?0ull-((values[a]>>(w-1))&1):values[(a+b+f)%N];
                    if(w==8) in.r[0]=(values[a]&~0xff00ull)|((hi&255)<<8);
                    else in.r[2]=hi;
                } else if(op->mode==COMPARE){
                    in.r[2]=f&1?values[a]:values[b];
                    in.ram[8]=values[a]^(f&1);
                    in.ram[9]=in.r[2]^((f>>1)&1);
                    /* Both replacement halves must differ on 16-byte success. */
                    if(op->width==128){
                        in.r[3]=~in.ram[8];
                        in.r[1]=~in.ram[9];
                    }
                }
                check(op,&in,&reported);
            }
        }
    }
    printf("%u comparisons %u native #DE %u mismatches\n",checks,faults,errors);
    return errors!=0 || !faults;
}
