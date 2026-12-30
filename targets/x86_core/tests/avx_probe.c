/* test_avx.py supplies the translated statements and fixed x86 probes. */
#include <stdio.h>
#include <stdlib.h>
#include <io.h>
#include <fcntl.h>
#include "xb_rt.h"
#include "xb_sse.h"

__declspec(align(32)) static u32 data_words[64], lanes[8][8];
static u32 r_ax, r_cx, r_dx, mx, base;
u32 rd32(u32 a) { return data_words[(a-base)/4]; }
void wr32(u32 a, u32 v) { data_words[(a-base)/4] = v; }
void xb_trap(XbCpu *c, u32 addr, u32 kind) { (void)c; fprintf(stderr, "%x %x\n", addr, kind); exit(2); }

static void translated(XbCpu *c, u32 id)
{
    XB_ENTER(c);
    switch (id) {
        /* statements */
    }
    XB_SAVE(c);
}

static void hardware(u32 id)
{
    u32 old = _mm_getcsr();
    _mm_setcsr(mx);
#ifdef _M_IX86
    /* load */
    switch (id) {
        /* probes */
    }
    /* save */
#else
    /* AVX-512DQ+VL is unavailable here. Compare each lane to its
       scalar hardware counterpart, including MXCSR sticky bits. */
    u64 values[2];
    memcpy(values, lanes[0], 16);
    for (int i = 0; i < 2; ++i) {
        if (id == 0) {
            __m128d r = _mm_cvtsi64_sd(_mm_setzero_pd(), (s64)values[i]);
            memcpy(&values[i], &r, 8);
        } else {
            __m128 a = _mm_castsi128_ps(_mm_cvtsi32_si128((int)lanes[0][i]));
            values[i] = (u64)_mm_cvttss_si64(a);
        }
    }
    memcpy(lanes[0], values, 16);
    memset(lanes[0]+4, 0, 16);
#endif
    mx = _mm_getcsr();
    _mm_setcsr(old);
}

int main(void)
{
    u32 input[135];
    (void)_setmode(_fileno(stdin), _O_BINARY);
    (void)_setmode(_fileno(stdout), _O_BINARY);
    while (fread(input, sizeof(input), 1, stdin) == 1) {
        XbCpu cpu = {0};
        base = input[2]; mx = input[3]; r_ax = input[4]; r_cx = input[5]; r_dx = input[6];
        memcpy(lanes, input+7, 256);
        memcpy(data_words, input+71, 256);
        if (input[0]) hardware(input[1]);
        else {
            cpu.mxcsr = mx; cpu.eax = r_ax; cpu.ecx = r_cx; cpu.edx = r_dx; cpu.edi = base;
            for (int i = 0; i < 8; ++i) {
                memcpy(cpu.xmm[i], lanes[i], 16);
                memcpy(cpu.ymm_hi[i], lanes[i]+4, 16);
            }
            translated(&cpu, input[1]);
            mx = cpu.mxcsr; r_ax = cpu.eax; r_cx = cpu.ecx; r_dx = cpu.edx;
            for (int i = 0; i < 8; ++i) {
                memcpy(lanes[i], cpu.xmm[i], 16);
                memcpy(lanes[i]+4, cpu.ymm_hi[i], 16);
            }
        }
        input[3] = mx; input[4] = r_ax; input[5] = r_cx; input[6] = r_dx;
        memcpy(input+7, lanes, 256);
        memcpy(input+71, data_words, 256);
        if (fwrite(input+3, 528, 1, stdout) != 1) return 1;
    }
    return 0;
}
