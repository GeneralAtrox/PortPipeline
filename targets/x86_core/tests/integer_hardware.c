/* Same input for native instruction and translated C. Never use a guest
 * address as a host pointer. Map its low 32 bits into a second guarded copy. */
#include <windows.h>
#include <stdio.h>
#include <stddef.h>
#include "xb_rt.h"
#include "xb_mmx.h"

typedef struct {
    u32 a,b,c,d,si,di,flags,pad;
    u32 x[2][4];
    u8 mem[256];
    u32 sp,bp,mx,restore,y[3][8];
} State;
_Static_assert(offsetof(State,mem)==64 && offsetof(State,flags)==24,"MASM layout");
_Static_assert(offsetof(State,sp)==320 && offsetof(State,y)==336,"extended MASM layout");
enum { OVERLAP, STACK, BRANCH, DECIMAL_OP, VECTOR, SHORT_REP, CPUID_OP,
       ALU, CMOV_MEM, SHIFT, IMM, DIVIDE, BIT, STRING, MEM, CAS64, BCD, XLAT, MMX, XMM, MMX_COUNT, XMM_COUNT };
typedef struct {
    const char *name;
    void (*native)(State *);
    void (*guest)(XbCpu *);
    int kind;
    u32 mask,imm;
} Op;

#ifdef ORACLE_SEH
/* Isolate the native fault boundary from the generated code. In particular
 * a host divide trap in translated C must never be counted as a guest #DE. */
static int capture(EXCEPTION_POINTERS *ep, State *s)
{
    DWORD code=ep->ExceptionRecord->ExceptionCode;
    CONTEXT *ctx=ep->ContextRecord;
    if (code!=EXCEPTION_INT_DIVIDE_BY_ZERO && code!=EXCEPTION_INT_OVERFLOW)
        return EXCEPTION_CONTINUE_SEARCH;
    s->flags=ctx->EFlags;
#ifdef _M_IX86
    s->a=ctx->Eax; s->d=ctx->Edx;
#else
    s->a=(u32)ctx->Rax; s->d=(u32)ctx->Rdx;
#endif
    return EXCEPTION_EXECUTE_HANDLER;
}

#if defined(EXTENDED) && defined(_M_IX86)
void word0(void),word1(void),word2(void),word3(void),word4(void);
static int transfer(EXCEPTION_POINTERS *ep,int delta)
{
    CONTEXT *ctx=ep->ContextRecord;
    if (ep->ExceptionRecord->ExceptionCode!=EXCEPTION_ACCESS_VIOLATION
        || ctx->Eip!=(ctx->Ecx&65535u) || ctx->Esp!=ctx->Edx+(u32)delta)
        return EXCEPTION_CONTINUE_SEARCH;
    return EXCEPTION_EXECUTE_HANDLER;
}

int control16(void)
{
    static void (*const test[])(void)={word0,word1,word2,word3,word4};
    static const int delta[]={2,18,2,-2,-2};
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    if ((uintptr_t)info.lpMinimumApplicationAddress<65536u) return 0;
    for (u32 i=0;i<_countof(test);i++) {
        __try { test[i](); return 0; }
        __except(transfer(GetExceptionInformation(),delta[i])) { /* expected low target */ }
    }
    return 1;
}
#endif

int hardware(const Op *op, State *s)
{
    __try { op->native(s); }
    __except(capture(GetExceptionInformation(),s)) { return 1; }
    return 0;
}
#else
int hardware(const Op *op, State *s);
int control16(void);
__declspec(align(32)) static State expected,actual;
static XbCpu cpu;
static int trap,bad_address,strict_of,low_memory;
static u32 reads,cases,failures,faults,of_diff;

static u32 addr(u32 n) { return (u32)(uintptr_t)(expected.mem+n); }
u8 *w_ptr(u32 a,u32 bytes,int write)
{
    u32 offset=a-addr(0);
    if (!write) ++reads;
    if (low_memory && a < 65536u) offset=(a+128u)&65535u;
    if (offset>sizeof(actual.mem)-bytes) {
        bad_address=1;
        offset=0;
    }
    return actual.mem+offset;
}
#define ACCESS(bits) \
u32 rd##bits(u32 a) { u##bits x; memcpy(&x,w_ptr(a,sizeof(x),0),sizeof(x)); return x; } \
void wr##bits(u32 a,u32 v) { u##bits x=(u##bits)v; memcpy(w_ptr(a,sizeof(x),1),&x,sizeof(x)); }
ACCESS(8)
ACCESS(16)
ACCESS(32)
void xb_divide_fault(XbCpu *c,u32 pc)
{
    if (c!=&cpu || pc!=4096) abort();
    trap=1;
}
#ifdef EXTENDED
#include <intrin.h>
#include "xb_simd.h"
void xb_trap(XbCpu *c,u32 a,u32 k) { (void)c; (void)a; (void)k; abort(); }
void xb_cpuid(u32 leaf,u32 sub,u32 out[4])
{
    int regs[4];
    __cpuidex(regs,(int)leaf,(int)sub);
    memcpy(out,regs,sizeof(regs));
}
#endif
#include "guest.inc"

static void compare(const Op *op,State *initial)
{
    u32 mask=op->mask, flags=initial->flags;
    int fault;
    expected=actual=*initial;
    trap=bad_address=0;
    cpu.eax=initial->a; cpu.ebx=initial->b; cpu.ecx=initial->c; cpu.edx=initial->d;
    cpu.esi=initial->si; cpu.edi=initial->di;
    cpu.cf=flags&1; cpu.pf=flags>>2&1; cpu.af=flags>>4&1; cpu.zf=flags>>6&1;
    cpu.sf=flags>>7&1; cpu.df=flags>>10&1; cpu.of=flags>>11&1;
    if (op->kind==MMX || op->kind==MMX_COUNT) {
        memcpy(&cpu.st[0].sig,initial->x[0],8);
        memcpy(&cpu.st[1].sig,initial->x[1],8);
    } else if (op->kind>=MMX) memcpy(cpu.xmm,initial->x,32);
    cpu.esp=initial->sp; cpu.ebp=initial->bp; cpu.mxcsr=initial->mx;
    if (op->kind==VECTOR) for (int i=0;i<3;i++) {
        memcpy(cpu.xmm[i],initial->y[i],16);
        memcpy(cpu.ymm_hi[i],initial->y[i]+4,16);
    }
    fault=hardware(op,&expected);
    if (op->kind==OVERLAP) expected.pad=actual.pad=0;
    reads=0;
    op->guest(&cpu);
    if (op->kind==CMOV_MEM && reads!=1) bad_address=1;
    actual.sp=cpu.esp; actual.bp=cpu.ebp; actual.mx=cpu.mxcsr;
    if (op->kind==VECTOR) for (int i=0;i<3;i++) {
        memcpy(actual.y[i],cpu.xmm[i],16);
        memcpy(actual.y[i]+4,cpu.ymm_hi[i],16);
    }
    actual.a=cpu.eax; actual.b=cpu.ebx; actual.c=cpu.ecx; actual.d=cpu.edx;
    actual.si=cpu.esi; actual.di=cpu.edi;
    actual.flags=cpu.cf|(cpu.pf<<2)|(cpu.af<<4)|(cpu.zf<<6)|(cpu.sf<<7)|(cpu.df<<10)|(cpu.of<<11);
    if (op->kind==MMX || op->kind==MMX_COUNT) {
        memcpy(actual.x[0],&cpu.st[0].sig,8);
        memcpy(actual.x[1],&cpu.st[1].sig,8);
    } else if (op->kind>=MMX) memcpy(actual.x,cpu.xmm,32);
    if (op->kind==SHIFT || op->kind==IMM) {
        u32 n=(op->kind==SHIFT ? initial->c : op->imm)&31u;
        if (!n) mask=0xcd5;
        if (n>1) {
            if ((actual.flags^expected.flags)&0x800) ++of_diff;
            if (!strict_of) mask&=~0x800u;
        }
    }
    if (fault) { mask=0xcd5; ++faults; }
    expected.flags&=mask;
    actual.flags&=mask;
    ++cases;
    if (bad_address || trap!=fault || memcmp(&expected,&actual,sizeof(State))) {
        if (failures++<12) {
            size_t k=0;
            while (k<sizeof(State) && ((u8 *)&actual)[k]==((u8 *)&expected)[k]) ++k;
            if (k<sizeof(State)) printf("byte %zu: %02x/%02x ",k,((u8 *)&expected)[k],((u8 *)&actual)[k]);
            printf("%s a=%08x b=%08x c=%08x d=%08x flags=%x "
                   "native=%08x/%08x/%x/%d C=%08x/%08x/%x/%d badaddr=%d\n",
                   op->name,initial->a,initial->b,initial->c,initial->d,flags,
                   expected.a,expected.d,expected.flags,fault,actual.a,actual.d,actual.flags,trap,bad_address);
        }
    }
}

static const u32 edge[]={0,1,~0u,0x7f,0x80,0xff,0x7fff,0x8000,0xffff,0x7fffffff,0x80000000,
                         0x80008000,0x7fff7fff,0x55aa55aa,0xdeadbeef,0x80808080};
static const u32 counts[]={0,1,2,7,8,9,15,16,17,31,32,33,63,64,65,255,~0u};
static const int offsets[]={-129,-65,-33,-32,-31,-17,-16,-15,-1,0,1,15,16,17,31,32,33,65,129};
static u32 flags(u32 k)
{
    return (k&1)|((k&2)<<1)|((k&4)<<2)|((k&24)<<3)|((k&96)<<5);
}

#ifdef EXTENDED
#include "extended_hardware.h"
#endif

static void matrix(const Op *op)
{
    State s={0};
    int kind=op->kind;
#ifdef EXTENDED
    if (kind<ALU) { extended(op); return; }
#endif
    u32 reps=128,cols=_countof(edge);
    u32 rows=_countof(edge);
    s.si=addr(64); s.di=addr(128);
    for (u32 k=0;k<sizeof(s.mem);k++) s.mem[k]=(u8)(k*137+9);
    if (kind==SHIFT) cols=36;
    if (kind==IMM || kind>=MMX) reps=4;
    if (kind==IMM) cols=3;
    if (kind==BIT) cols=_countof(offsets);
    if (kind==BCD || kind==XLAT) { rows=256; cols=1; reps=8; }
    if (kind==DIVIDE) reps=8;
    if (kind==MMX_COUNT || kind==XMM_COUNT) cols=_countof(counts)+1;
    for (u32 i=0;i<rows;i++) for (u32 j=0;j<cols;j++) {
        s.a=i<_countof(edge) ? edge[i] : i;
        s.b=edge[j%_countof(edge)];
        s.c=0x12345678;
        s.d=s.b^0x7890abcd;
        if (kind==SHIFT) { s.c=j==35 ? 255 : j==34 ? 63 : j; s.b=edge[(i+j+1)%_countof(edge)]; }
        if (kind==BIT) s.b=(u32)offsets[j];
        if (kind==BCD || kind==XLAT) s.a=0xabcd1200|i;
        if (kind==XLAT) s.b=addr(0);
        if (kind==STRING) s.c=j%4==3 ? 7 : j%4;
        if (kind>=MMX) {
            for (u32 k=0;k<4;k++) {
                s.x[0][k]=edge[(i+k*(i!=11))%_countof(edge)];
                s.x[1][k]=edge[(j+3*k*(j!=11))%_countof(edge)];
            }
            if (kind>=MMX_COUNT) {
                s.x[1][0]=j<_countof(counts) ? counts[j] : 1;
                s.x[1][1]=j==_countof(counts);
            }
        }
        for (u32 k=0;k<reps;k++) {
            s.flags=flags(reps==128 ? k : (k&1)*1u+(k&2)*2u+(k&4)*16u);
            if (kind==IMM || kind>=MMX) s.flags=flags((k&1)+126*(k>>1));
            if (kind==DIVIDE) {
                static const u32 high[]={0,~0u,0x80000000,1};
                s.d=high[k%4];
            }
            if (kind==STRING) {
                for (int h=-7;h<=7;h++) {
                    u32 value=(j&4) ? s.a : (u32)h*0x1030701u;
                    memcpy(s.mem+64+4*h,&value,4);
                    memcpy(s.mem+128+4*h,&value,4);
                }
                if (j&8) { s.mem[129]^=1; s.mem[127]^=2; }
            }
            if (kind==MEM || kind==CAS64) {
                u32 value=(k&1) ? s.a : s.b;
                memcpy(s.mem+64,&value,4);
                memcpy(s.mem+68,&s.d,4);
            }
            compare(op,&s);
        }
    }
}

int main(int argc,char **argv)
{
    /* Optional named reference core. A hybrid CPU can supply different
     * undefined OF values after a thread migration mid-matrix. */
    if (argc==2) {
        unsigned long index=strtoul(argv[1],NULL,10);
        if (index>=sizeof(DWORD_PTR)*8 || !SetThreadAffinityMask(GetCurrentThread(),(DWORD_PTR)1<<index)) return 2;
        strict_of=1;
    }
#if defined(EXTENDED) && defined(_M_IX86)
    if (!control16()) return 3;
    puts("word transfers=5");
#endif
    for (u32 i=0;i<_countof(ops);i++) {
        u32 before=failures,obs=of_diff;
        matrix(ops+i);
        if (before!=failures) printf("%s failures=%u\n",ops[i].name,failures-before);
        if (of_diff!=obs) printf("%s undefined OF differences=%u\n",ops[i].name,of_diff-obs);
    }
    printf("%zu encodings, %u cases, %u #DE, %u undefined OF differences, %u mismatches\n",
           _countof(ops),cases,faults,of_diff,failures);
#ifdef EXTENDED
    return failures!=0 || !software();
#else
    return failures!=0 || !faults;
#endif
}
#endif
