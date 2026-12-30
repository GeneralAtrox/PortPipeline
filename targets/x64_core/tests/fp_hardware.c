/* Native instructions run with the actual guest masks. On #XM the Windows
   context contains the sticky bits and the interrupted destination is intact. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <setjmp.h>
static jmp_buf escape;
#define abort() longjmp(escape,1)
#include "x64_cpu.h"

_Static_assert(XFP_CONTEXT==offsetof(EXCEPTION_POINTERS,ContextRecord),"Win64 exception ABI");
_Static_assert(XFP_MXCSR==offsetof(CONTEXT,MxCsr),"Win64 MXCSR ABI");

typedef union Bits { u32 d[8]; u64 q[4]; } Bits;
typedef struct State { Bits r[3]; u64 integer; u32 mx,flags; } State;
typedef struct Case {
    const char *label;
    void (*native)(State *);
    void (*plain)(X64Cpu *),(*frame)(X64Cpu *),(*dead)(X64Cpu *);
    int wide,ternary;
} Case;
typedef struct Stack { u64 a,b,cw,result; u32 sw,flags; } Stack;
typedef struct StackCase { void (*native)(Stack *,void *); void (*guest)(X64Cpu *); } StackCase;
#include "cases.inc"

static const u32 singles[]={
    0,0x80000000,0x3f800000,0xbf800000,0x7f800000,0xff800000,1,0x807fffff,
    0x7fc00012,0xff800034,0xffc00056,0x7f800078,0x3fc00000,0xc0200000,
    0x4effffff,0x4f000000,0xcf000000,0xcf000001,0x5effffff,0x5f000000,
    0xdf000000,0xdf000001,0x7f7fffff,0x00800000,0x3f000000,0x40400000,
    0x7fffffff,0x477ff000,0x33800000,0x3f800001
};
static const u64 doubles[]={
    0,0x8000000000000000,0x3ff0000000000000,0xbff0000000000000,0x7ff0000000000000,
    0xfff0000000000000,1,0x800fffffffffffff,0x7ff8000000000012,0xfff0000000000034,
    0xfff8000000000056,0x7ff0000000000078,0x3ff8000000000000,0xc004000000000000,
    0x41dfffffffc00000,0x41e0000000000000,0xc1e0000000000000,0xc1e0000000200000,
    0x43dfffffffffffff,0x43e0000000000000,0xc3e0000000000000,0xc3e0000000000001,
    0x7fefffffffffffff,0x0010000000000000,0x3fe0000000000000,0x4008000000000000,
    0x7fffffffffffffff,0x47effffff0000000,0x36a0000000000000,0x3ff0000000000001
};
static const u64 integers[]={INT32_MAX,0x80000000,INT64_MAX,0x8000000000000000,0,1,UINT64_MAX};
enum { N=sizeof singles/sizeof *singles };
_Static_assert(N==sizeof doubles/sizeof *doubles,"paired corpus");

static int caught(EXCEPTION_POINTERS *p,State *s)
{
    DWORD code=p->ExceptionRecord->ExceptionCode;
    if(code<EXCEPTION_FLT_DENORMAL_OPERAND || code>EXCEPTION_FLT_UNDERFLOW)
        return EXCEPTION_CONTINUE_SEARCH;
    s->mx=p->ContextRecord->MxCsr;
    return EXCEPTION_EXECUTE_HANDLER;
}

static __declspec(noinline) int native_run(const Case *op,State *ref)
{
    __try {
        op->native(ref);
        _mm_setcsr(0x1f80);
        return 0;
    } __except(caught(GetExceptionInformation(),ref)) {
        _mm_setcsr(0x1f80);
        return 1;
    }
}

static X64Cpu cpu;
void xb_x87_stop(XbCpu *c,const char *msg){(void)c;fprintf(stderr,"%s\n",msg);exit(3);}
u32 rd16(u32 a){(void)a;exit(4);}
u32 rd32(u32 a){(void)a;exit(4);}
void wr16(u32 a,u32 b){(void)a;(void)b;exit(4);}
void wr32(u32 a,u32 b){(void)a;(void)b;exit(4);}

static u8 *mapped(X64Cpu *c,u64 a,u32 n,int write)
{
    (void)write;
    if(a+n>sizeof(Stack)) exit(5);
    return (u8 *)c->context+a;
}

static int stack_check(void)
{
    __declspec(align(16)) u8 saved[512];
    unsigned count=0;
    for(unsigned k=0;k<sizeof stack_cases/sizeof *stack_cases;k++)
        for(unsigned mode=0;mode<16;mode++) for(unsigned a=0;a<N;a++) for(unsigned b=0;b<N;b++){
            Stack ref={doubles[a],doubles[b],0x37f|((mode&3)<<10),0,0,0},data=ref;
            u32 mx=0x1f80u|((mode>>2)<<13)|(a&1?64u:0)|(b&1?0x8000u:0);
            x64_init(&cpu);
            cpu.map=mapped;
            cpu.context=&data;
            cpu.fp.mxcsr=mx;
            _mm_setcsr(mx);
            stack_cases[k].native(&ref,saved);
            stack_cases[k].guest(&cpu);
            u32 host=_mm_getcsr();
            _mm_setcsr(0x1f80);
            u32 sw=xb_fnstsw(&cpu.fp);
            if(mx!=host || mx!=cpu.fp.mxcsr || data.result!=ref.result || ((sw^ref.sw)&0x383f)
                    || (k<2 && ((ref.flags^cpu.flags)&STATUS))){
                printf("x87 %u mode %u a %u b %u SW %x/%x result %llx/%llx\n",
                       k,mode,a,b,ref.sw,sw,ref.result,data.result);
                return 0;
            }
            count++;
        }
    printf("%u x87 checks\n",count);
    return 1;
}

static int guest_run(void (*fn)(X64Cpu *),const State *s)
{
    cpu.rax=cpu.rcx=cpu.rdx=s->integer;
    cpu.fp.mxcsr=s->mx;
    cpu.flags=s->flags;
    for(int j=0;j<3;j++) memcpy(cpu.ymm[j].b,&s->r[j],32);
    if(setjmp(escape)) return 1;
    fn(&cpu);
    return 0;
}

static Bits lanes(int wide,int index,int mixed)
{
    Bits v;
    for(int j=0;j<(wide?4:8);j++){
        int k=(index+(mixed?7*j:0))%N;
        if(wide) v.q[j]=doubles[k]; else v.d[j]=singles[k];
    }
    return v;
}

static unsigned checks, faults, bad;
static void check(const Case *op,int a,int b,int mixed,u32 mx,unsigned *reported)
{
    State s;
    s.r[0]=lanes(op->wide,a,mixed);
    s.r[1]=lanes(op->wide,b,mixed);
    s.r[2]=lanes(op->wide,(a+2*b+3)%N,mixed);
    if(op->ternary){
        s.r[2]=s.r[1];
        s.r[1]=s.r[0];
    }
    s.integer=integers[a%7];
    s.flags=STATUS|2u;
    s.mx=mx;
    State ref=s;
    int fault=native_run(op,&ref);
    faults+=fault;
    for(int frame=0;frame<(op->dead && !mixed?3:2);frame++){
        int stop=guest_run(frame==2?op->dead:frame?op->frame:op->plain,&s);
        int data=cpu.rax!=ref.integer || ((ref.flags^cpu.flags)&STATUS)
            || memcmp(&ref.r[0],cpu.ymm[0].b,32);
        unsigned reason=(stop!=fault?1u:0u)|(cpu.fp.mxcsr!=ref.mx?2u:0u)|(data && frame!=2?4u:0u)
            |(_mm_getcsr()!=0x1f80?8u:0u);
        checks++;
        if(!reason) continue;
        bad++;
        if(*reported & (1u<<reason)) continue;
        *reported|=1u<<reason;
        printf("%s frame%d idx%d,%d mix%d %04x reason%u: native %d %04x %llx %llx %x guest %d %04x %llx %llx %x\n",
               op->label,frame,a,b,mixed,mx,reason,fault,ref.mx,ref.r[0].q[0],ref.integer,ref.flags&STATUS,
               stop,cpu.fp.mxcsr,cpu.ymm[0].q[0],cpu.rax,cpu.flags&STATUS);
    }
}

/* Shared fixed part 17, round 161 in the two client traces. The exact
   subnormal sum raises #U with UM clear even though UE was already set. */
static int fixed_underflow(void)
{
    const Case *op=&cases[FIXED_ADD];
    State s={0};
    s.r[0].d[0]=1;
    s.r[1].d[0]=0x79;
    s.mx=0x1532;
    State ref=s;
    if(!native_run(op,&ref) || ref.mx!=s.mx) return 0;
    if(!guest_run(op->plain,&s) || cpu.fp.mxcsr!=ref.mx || cpu.ymm[0].d[0]!=1) return 0;
    if(!guest_run(op->frame,&s) || cpu.fp.mxcsr!=ref.mx || cpu.ymm[0].d[0]!=1) return 0;
    ref.mx=0x1f80;
    if(native_run(op,&ref) || ref.mx!=0x1f82 || ref.r[0].d[0]!=0x7a) return 0;
    puts("ADDSS 00000001+00000079 MXCSR 1532 fault, 1f80 -> 1f82 result 0000007a");
    return 1;
}

int main(void)
{
    u32 host=_mm_getcsr();
    _mm_setcsr(0x1f80);
    if(!fixed_underflow() || !stack_check()) return 2;
    for(unsigned j=0;j<sizeof cases/sizeof *cases;j++){
        unsigned reported=0;
        for(unsigned m=0;m<16;m++){
            u32 control=((m&3)<<13)|((m&4)<<4)|((m&8)<<12);
            for(int a=0;a<N;a++){
                for(int b=0;b<(a<12?12:1);b++)
                    check(&cases[j],a,a<12?b:a,0,control|0x1f80,&reported);
                for(int mask=0;mask<8;mask++){
                    u32 field=mask==0?0:mask==7?63:63^(1u<<(mask-1));
                    check(&cases[j],a,(a*7+3)%N,1,control|(field<<7)|(a%5==0?0x10:0),&reported);
                }
            }
        }
    }
    _mm_setcsr(host);
    printf("%zu forms %u checks %u native faults %u mismatches\n",sizeof cases/sizeof *cases,checks,faults,bad);
    return bad!=0;
}
