/* The MASM side never calls a C floating-point expression. For SIMD faults,
 * sample the faulting instruction's context. For x87, FNSTSW observes the
 * pending exception without delivering it or changing the condition codes. */
#include <windows.h>
#include <stdio.h>
#include <intrin.h>
#include <stddef.h>
#include "xb_x87_chop.h"
#include "xb_mmx.h"

typedef union { u32 d[4]; u64 q[2]; XbF80 f; } Value;
typedef struct {
    Value a,b;
    u32 control,eax,flags,sw;
    u64 mem,pad;
    u32 env[7];
} State;
_Static_assert(offsetof(State,env)==64, "MASM state layout");
typedef struct {
    const char *name;
    void (*native)(State *);
    void (*guest)(XbCpu *);
    int fpu,wide,mm;
} Op;
/* Keep fault capture independent of the compiler under test. In x86
 * clang-cl, the first unmasked UCOMISS escapes a local __try filter. */
#ifdef ORACLE_SEH
static int fault(EXCEPTION_POINTERS *ep,State *s)
{
    CONTEXT *ctx=ep->ContextRecord;
    DWORD code=ep->ExceptionRecord->ExceptionCode;
    if (code<EXCEPTION_FLT_DENORMAL_OPERAND || code>EXCEPTION_FLT_UNDERFLOW)
        return EXCEPTION_CONTINUE_SEARCH;
    s->flags=ctx->EFlags;
#ifdef _M_IX86
    /* Win32 carries the FXSAVE image in ExtendedRegisters. */
    memcpy(&s->control,ctx->ExtendedRegisters+24,4);
    memcpy(&s->a,ctx->ExtendedRegisters+160,16);
    s->eax=ctx->Eax;
#else
    s->control=ctx->MxCsr;
    s->eax=(u32)ctx->Rax;
    memcpy(&s->a,&ctx->Xmm0,16);
#endif
    return EXCEPTION_EXECUTE_HANDLER;
}

int hardware(const Op *op,State *s)
{
    __try { op->native(s); }
    __except(fault(GetExceptionInformation(),s)) { return 1; }
    return (s->sw&128)!=0;
}

#else
int hardware(const Op *op,State *s);
static State actual;
static XbCpu cpu;
static jmp_buf stop;
static int trapped;

u32 rd32(u32 p) { u32 v; memcpy(&v,(u8 *)&actual+p,4); return v; }
void wr32(u32 p,u32 v) { memcpy((u8 *)&actual+p,&v,4); }
void wr16(u32 p,u32 v) { memcpy((u8 *)&actual+p,&v,2); }
void xb_trap(XbCpu *c,u32 pc,u32 kind)
{
    (void)c;
    if (pc!=4096 || kind!=19) abort();
    trapped=1;
}
void xb_x87_stop(XbCpu *c,const char *why)
{
    (void)c;
    (void)why;
    longjmp(stop,1);
}
#include "guest.inc"

static const u32 single[]={
    0,0x80000000,0x3f800000,0xbf800000,0x7f800000,0xff800000,1,0x807fffff,
    0x7fc00123,0xff800124,0x3fc00000,0xbf000000,0x4effffff,0xcf000000,
    0x4f000000,0xcf000001,0x7f7fffff,0xffffffff
};
static const u64 wide[]={
    0,0x8000000000000000,0x3ff0000000000000,0xbff0000000000000,
    0x7ff0000000000000,0xfff0000000000000,1,0x800fffffffffffff,
    0x7ff8000012345678,0xfff0000000000124,0x3ff8000000000000,0xbfe0000000000000,
    0x41dfffffffc00000,0xc1e0000000000000,0x41dfffffffe00000,0xc1e0000000180000,
    0x7fefffffffffffff,0xffffffffffffffff
};
#define TOP (1ull<<63)
static const XbF80 ext[]={
    {0,0},{0,0x8000},{TOP,0x3fff},{TOP,0xbfff},{TOP,0x7fff},{TOP,0xffff},
    {1,0},{TOP-1,0x8000},{TOP+(TOP>>1)+123,0x7fff},{TOP+123,0xffff},
    {TOP+(TOP>>1),0x3fff},{TOP,0xbffe},{0xfffffffe00000000,0x401d},{TOP,0xc01e},
    {TOP,0x401e},{TOP+1,0xc01e},{TOP,0x400e},{TOP,0xc00e},
    {TOP,0x403e},{TOP,0xc03e},{TOP,0x407f},{TOP,0x43ff},{TOP,0x3f6a},
    {TOP,0x3bcc},{TOP+1,0x3f81},{TOP+1,0x3c01},{~0ull,0x7ffe},
    {TOP+(1ull<<39),0x3fff},{TOP+1024,0xbfff},{TOP,0x3bcd},{TOP,0xbf6a},
    {~0ull,0x3f80},{~0ull,0x3c00},{0xffffff0000000000,0x3f80},
    {0xffffffffffffff00,0x403d},{0xffffffffffffff00,0xc03d}
};

static const u32 mm_bits[]={0,0x80000000,1,0x807fffff,0x3f800000,0xbf800000,0x3fc00000,0xc0200000};

static Value input(const Op *op,unsigned i,unsigned step)
{
    Value v={0};
    if (op->fpu) v.f=ext[i];
    else if (op->mm) {
        v.d[0]=mm_bits[i];
        v.d[1]=mm_bits[(i+step)%_countof(mm_bits)];
    } else if (op->wide) {
        for (unsigned k=0;k<2;k++) v.q[k]=wide[(i+k*step)%_countof(wide)];
    } else {
        for (unsigned k=0;k<4;k++) v.d[k]=single[(i+k*step)%_countof(single)];
    }
    return v;
}

static int check(const Op *op,u32 i,u32 j,u32 control,int verbose)
{
    State ref={0};
    ref.a=input(op,i,3);
    ref.b=input(op,j,5);
    ref.control=control;
    ref.eax=0x12345678;
    ref.flags=0x891;
    ref.mem=0x5555555555555555;
    if (op->fpu==2) ref.mem=op->wide ? wide[j] : single[j];
    actual=ref;
    int raised=hardware(op,&ref);
    _mm_setcsr(0x1f80);
    ref.flags&=0x8d5;
    memset(&cpu,0,sizeof cpu);
    cpu.eax=actual.eax;
    cpu.of=cpu.af=cpu.sf=cpu.cf=1;
    cpu.mxcsr=op->fpu ? 0x1f80 : control;
    memcpy(cpu.xmm[0],&actual.a,16);
    memcpy(cpu.xmm[1],&actual.b,16);
    if (op->fpu) xb_fldcw(&cpu,control);
    else cpu.fcw=0x37f;
    cpu.fsw=XF_C1|(cpu.fcw&XF_ZE);
    cpu.ftop=6;
    cpu.fempty=63;
    cpu.st[6]=actual.a.f;
    cpu.st[7]=actual.b.f;
    if (op->mm) {
        cpu.st[0].sig=actual.a.q[0];
        cpu.st[1].sig=actual.b.q[0];
    }
    trapped=0;
    if (setjmp(stop)) trapped=1;
    else { op->guest(&cpu); if (op->fpu) xb_fwait(&cpu); }
    actual.flags=cpu.cf|(cpu.pf<<2)|(cpu.af<<4)|(cpu.zf<<6)|(cpu.sf<<7)|(cpu.of<<11);
    actual.eax=cpu.eax;
    if (op->fpu) {
        actual.sw=xb_fnstsw(&cpu);
        actual.control=cpu.fcw;
    } else {
        actual.control=cpu.mxcsr;
        if (op->mm) {
            if (cpu.ftop || cpu.fempty || cpu.st[0].se!=0xffff) return 1;
            actual.a.q[0]=cpu.st[0].sig;
        } else memcpy(&actual.a,cpu.xmm[0],16);
    }
    u32 empty=0;
    for (int k=0;k<8;k++)
        if (((ref.env[2]>>(2*k))&3)==3) empty|=1u<<k;
    if (trapped==raised && (!op->fpu || cpu.fempty==empty) &&
        !memcmp(&actual,&ref,offsetof(State,env)) && _mm_getcsr()==0x1f80) return 0;
    if (verbose)
        printf("%s %u,%u cw=%04x hw/C trap=%d/%d csr=%x/%x sw=%x/%x flags=%x/%x "
               "mem=%llx/%llx eax=%x/%x lane=%llx/%llx host=%x empty=%x/%x\n",
               op->name,i,j,control,raised,trapped,ref.control,actual.control,ref.sw,actual.sw,
               ref.flags,actual.flags,ref.mem,actual.mem,ref.eax,actual.eax,ref.a.q[0],actual.a.q[0],_mm_getcsr(),empty,cpu.fempty);
    return 1;
}

int main(void)
{
    static const u32 masks[]={0,1,2,4,8,16,32,39,63};
    static const u32 pc[]={0,2,3};
    u32 total=0,failed=0;
    int caps[4];
    __cpuid(caps,0x80000001);
    printf("CPUID 3DNow! %u\n",(u32)caps[3]>>31);
    for (unsigned n=0;n<_countof(ops);n++) {
        const Op *op=ops+n;
        if (op->mm>=2 && !((u32)caps[3]>>31)) continue;
        if (op->mm==3 && !(caps[3]&(1<<30))) continue;
        u32 count=op->fpu ? _countof(ext) : op->mm ? _countof(mm_bits) : _countof(single);
        u32 errors=0;
        for (u32 m=0;m<_countof(masks);m++)
        for (u32 k=0;k<(op->fpu ? 3u : 4u);k++)
        for (u32 r=0;r<4;r++) {
            u32 ctrl=op->fpu ? (0x7f^masks[m])|(pc[k]<<8)|(r<<10) :
                (0x1f90^(masks[m]<<7))|(r<<13)|((k&1)<<6)|((k>>1)<<15);
            u32 prior=errors;
            for (u32 i=0;i<count;i++)
            for (u32 j=0;j<(op->fpu==2 ? _countof(single) : count);j++) {
                if (op->fpu && strncmp(op->name,"fcom",4) && j) break;
                if (!op->fpu && !strncmp(op->name,"cvt",3) && i) continue;
                errors+=check(op,i,j,ctrl,errors==prior && errors<40);
                total++;
            }
        }
        if (errors) printf("%s mismatches=%u\n",op->name,errors);
        failed+=errors;
    }
    printf("hardware vectors=%u mismatches=%u\n",total,failed);
    return failed!=0;
}
#endif
