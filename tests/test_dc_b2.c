/* Execute verified retail instructions with xemu. No retail bytes in the kit.
 * The staged display body supplies the variant-specific driver addresses. */
#include <assert.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "xe.h"
#include "display_stop.c"
#include "sofdec_quad.c"

#define BASE 0x8c010000u
#define QUAD 0x8c800000u
#define SP 0x8cf00000u
static u8 ram[1 << 24];
static u32 calls[6][3], ncall, waits, delay;

static u8 *ptr(u32 a)
{
    assert(a >= 0x8c000000u && a <= 0x8cfffffcu);
    return ram + (a & 0xffffffu);
}
u32 rd32(u32 a) { u32 v; memcpy(&v, ptr(a), 4); return v; }
void wr32(u32 a, u32 v) { memcpy(ptr(a), &v, 4); }
f32 rdf32(u32 a) { f32 v; memcpy(&v, ptr(a), 4); return v; }
void wrf32(u32 a, f32 v) { memcpy(ptr(a), &v, 4); }
u32 xe_rd_text(u32 a, int n) { assert(n == 2 || n == 4); return rd32(a) & (n == 2 ? 65535u : ~0u); }
u32 xe_rd(u32 a, int n) { return xe_rd_text(a, n); }
void xe_wr(u32 a, u32 v, int n) { assert(n == 4); wr32(a, v); }
void xe_fail(const char *why, u32 pc, u32 op) { fprintf(stderr, "%s %x %x\n", why, pc, op); abort(); }
void xe_pref(u32 a) { (void)a; abort(); }
void xe_set_sr(Xe *x, u32 v) { (void)x; (void)v; abort(); }
void xe_set_fpscr(Xe *x, u32 v) { (void)x; (void)v; abort(); }
u32 xe_sr(const Xe *x) { (void)x; abort(); }
void sh4_ldc_vbr(u32 v) { (void)v; abort(); }
void sh4_fsca(u32 v, f32 *s, f32 *c) { (void)v; (void)s; (void)c; abort(); }
f32 sh4_fipr(const f32 a[4], const f32 b[4]) { (void)a; (void)b; abort(); }
f32 sh4_fmac(f32 a, f32 b, f32 c) { (void)a; (void)b; (void)c; abort(); }
int port_tx_fpu_whole(int whole) { return whole; }

void tc_spin(void)
{
    assert(waits < delay);
    if (++waits == delay) wr32(KM_VBLANK_COUNT, rd32(KM_VBLANK_COUNT) + 1);
}

static u32 driver(u32 fn, u32 a, u32 b)
{
    assert(ncall < 6);
    calls[ncall][0] = fn;
    if (fn == FN_KMI_WRITE_REGISTER) {
        calls[ncall][1] = a;
        calls[ncall][2] = b;
    } else if (fn == FN_KMI_RESET_INTERRUPT_COUNTERS) wr32(KM_FB_R_CTRL, ~rd32(KM_FB_R_CTRL));
    else if (fn == FN_KMI_RESET_TILE_ACCELERATOR) wr32(KM_VO_CONTROL, ~rd32(KM_VO_CONTROL));
    else abort();
    ncall++;
    return ~0u;
}
u32 tc_call(u32 fn, const TcArgs *a) { return driver(fn, a->r[0], a->r[1]); }

static u32 retail(u32 entry, u32 stretch)
{
    Xe x = {0};
    x.pr = XE_SENTINEL;
    x.r[15] = SP;
    x.r[4] = QUAD;
    x.r[5] = stretch;
    u32 steps = 0;
    for (u32 pc = entry; pc != XE_SENTINEL;) {
        assert(++steps < 1000);
        if (pc == FN_KMI_WRITE_REGISTER || pc == FN_KMI_RESET_INTERRUPT_COUNTERS || pc == FN_KMI_RESET_TILE_ACCELERATOR) {
            x.r[0] = driver(pc, x.r[4], x.r[5]);
            pc = x.pr;
            continue;
        }
        x.pc = pc;
        x.slot = x.branch = 0;
        xe_exec(&x, (u16)rd32(pc));
        if (x.branch == 1) {
            pc = x.target;
            x.pc += 2;
            x.slot = 1;
            x.branch = 0;
            xe_exec(&x, (u16)rd32(x.pc));
            assert(!x.branch);
        } else {
            if (x.branch == 2 && x.target < pc) tc_spin();
            pc = x.branch == 2 ? x.target : pc + 2;
        }
    }
    assert(x.r[15] == SP);
    return x.r[0];
}

static void check_stop(u32 pc)
{
    for (u32 i = 0; i < 1024; i++) {
        u32 expected[6][3];
        delay = 1 + i % 11;
        for (int native = 0; native < 2; native++) {
            waits = ncall = 0;
            memset(calls, 0, sizeof calls);
            wr32(KM_FB_R_CTRL, i * 435781u);
            wr32(KM_VO_CONTROL, ~i);
            wr32(KM_VBLANK_COUNT, ~i);
            wr32(KM_DISPLAY_STOPPED, 0);
            assert((native ? dc_display_stop() : retail(pc, 0)) == 0);
            assert(waits == delay && ncall == 6 && rd32(KM_DISPLAY_STOPPED) == 1);
            if (!native) memcpy(expected, calls, sizeof calls);
            else assert(!memcmp(expected, calls, sizeof calls));
        }
    }
    puts("1024 display stops, 0 mismatches");
}

static void check_movie(u32 pc)
{
    static const u32 widths[] = {1, 160, 319, 320, 321, 351, 352, 353, 639, 640, 641, 1920};
    static const u32 heights[] = {1, 239, 240, 241, 319, 320, 321, 337, 359, 360, 361, 479, 480, 481, 1080};
    for (u32 i = 0; i < 18000; i++) {
        u8 initial[248], expected[248];
        u32 stretch = (i / 180) % 4;
        memset(ptr(QUAD), 0xa5, sizeof initial);
        wr32(QUAD + 36, widths[i % 12]);
        wr32(QUAD + 40, heights[(i / 12) % 15]);
        wr32(QUAD + 44, 256 + i % 789);
        wr32(QUAD + 48, 128 + i % 911);
        wrf32(QUAD + 52, 640 + (f32)(i % 17) * 31.25f);
        wrf32(QUAD + 56, 480 + (f32)(i % 37) * 4.75f);
        memcpy(initial, ptr(QUAD), sizeof initial);
        u32 r0 = retail(pc, stretch);
        memcpy(expected, ptr(QUAD), sizeof expected);
        memcpy(ptr(QUAD), initial, sizeof initial);
        u32 result = dc_sofdec_quad(QUAD, (s32)stretch);
        if (result != r0 || memcmp(expected, ptr(QUAD), sizeof expected)) {
            fprintf(stderr, "quad %u r0 %x vs %x\n", i, r0, result);
            for (u32 j = 0; j < sizeof expected; j++)
                if (expected[j] != ptr(QUAD)[j]) fprintf(stderr, "+%u %x vs %x\n", j, expected[j], ptr(QUAD)[j]);
            exit(1);
        }
    }
    puts("18000 movie quads, 0 mismatches");
}

int main(int argc, char **argv)
{
    assert(argc == 3);
    _setmode(_fileno(stdin), _O_BINARY);
    assert(fread(ptr(BASE), 1, 0x700000, stdin) > 0);
    u32 pc = strtoul(argv[2], NULL, 16);
    if (!strcmp(argv[1], "quad")) check_movie(pc);
    else check_stop(pc);
    return 0;
}
