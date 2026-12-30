/* test_wide_simd.py inserts the lifted statements and raw Intel probes.
   Jobs and results are little-endian words. No executable guest inputs. */
#include <stdio.h>
#include <stdlib.h>
#include <io.h>
#include <fcntl.h>
#include "xb_rt.h"
#include "xb_mmx.h"
#include "xb_simd.h"

static u32 arg[18], outcome[26];
__declspec(align(16)) static u32 data_bytes[8];
u32 rd32(u32 a) { return data_bytes[a >> 2]; }
u32 rd16(u32 a) { return (rd32(a) >> ((a & 2) * 8)) & 65535u; }
u32 rd8(u32 a) { return (rd32(a) >> ((a & 3) * 8)) & 255u; }
void wr32(u32 a, u32 v) { data_bytes[a >> 2] = v; }
void wr8(u32 a, u32 v) { ((u8 *)data_bytes)[a] = (u8)v; }
void wr16(u32 a, u32 v) { memcpy((u8 *)data_bytes + a, &v, 2); }
void xb_trap(XbCpu *c, u32 addr, u32 kind) { (void)c; fprintf(stderr, "trap %x %u\n", addr, kind); exit(2); }
void xb_x87_stop(XbCpu *c, const char *why) { (void)c; fprintf(stderr, "%s\n", why); exit(3); }

static void translated(XbCpu *c, u32 k)
{
    XB_ENTER(c);
    switch (k) {
        /* translated */
    }
    XB_SAVE(c);
}

#ifdef _M_IX86
static __declspec(noinline) void hardware_mmx(u32 k)
{
    __asm movq mm0, qword ptr [arg+8]
    __asm movq mm1, qword ptr [arg+24]
    __asm lea edi, data_bytes
    switch (k) {
        /* hardware MMX */
    }
    __asm movq qword ptr [outcome+96], mm0
    __asm mov dword ptr [outcome+92], 0
    __asm emms
}

static void hardware(u32 k)
{
    u32 sw = 0, cw = 0;
    __asm fninit
    _mm_setcsr(arg[0]);
    switch (k) {
        /* hardware */
    }
    outcome[0] = _mm_getcsr();
    __asm fnstsw word ptr [sw]
    __asm fnstcw word ptr [cw]
    outcome[4] &= 0x8d5u;
    outcome[21] = cw;
    outcome[22] = sw;
    __asm fninit
}
#endif

int main(void)
{
    u32 job[2];
    (void)_setmode(_fileno(stdin), _O_BINARY);
    (void)_setmode(_fileno(stdout), _O_BINARY);
    while (fread(job, sizeof(job), 1, stdin) == 1 && fread(arg, sizeof(arg), 1, stdin) == 1) {
        XbCpu cpu = {0};
        u32 old = _mm_getcsr();
        memset(outcome, 0, sizeof(outcome));
        memcpy(data_bytes, arg + 10, 32);
#ifdef _M_IX86
        if (job[0]) {
            outcome[23] = 255;
            hardware(job[1]);
            if (arg[1] == 0u) { /* Guest XCR0 is the declared x87 and SSE subset. */
                outcome[1] &= 3u;
                outcome[3] = 0;
            }
            _mm_setcsr(old);
        } else
#endif
        {
            cpu.mxcsr = arg[0];
            cpu.ecx = arg[1];
            memcpy(cpu.xmm, arg + 2, 32);
            xb_fninit(&cpu);
            /* setup */
            translated(&cpu, job[1]);
            if (_mm_getcsr() != old) { fprintf(stderr, "host CSR changed at %u\n", job[1]); return 4; }
            outcome[0] = cpu.mxcsr;
            outcome[1] = cpu.eax;
            outcome[2] = cpu.ecx;
            outcome[3] = cpu.edx;
            outcome[4] = cpu.cf | cpu.pf << 2 | cpu.af << 4 | cpu.zf << 6 | cpu.sf << 7 | cpu.of << 11;
            memcpy(outcome + 5, cpu.xmm, 32);
            outcome[21] = cpu.fcw;
            outcome[22] = xb_fnstsw(&cpu);
            outcome[23] = cpu.fempty;
            memcpy(outcome + 24, &cpu.st[0].sig, 8);
        }
        memcpy(outcome + 13, data_bytes, 32);
        if (fwrite(outcome, sizeof(outcome), 1, stdout) != 1) return 1;
    }
    return 0;
}
