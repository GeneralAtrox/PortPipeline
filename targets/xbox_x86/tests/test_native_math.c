/* Differential oracle: integer x87 translation helpers, and optionally the
 * game's original translated D3DX units. No guest runtime or OS is started. */
#include <stdio.h>
#include <stdlib.h>
#include "xbp_math.h"

static u8 ram[0x600000];
u8 *xbp_mem = ram;
u16 xbp_direct_span[1u << 20];
u32 xbp_vm_alias[1u << 20];
u64 xbp_ticks;
void xbp_tick_slow(XbCpu *c, u32 sp) { (void)c; (void)sp; }
void xbp_nm_diff(XbpNmStat *m, u32 what, u32 got, u32 want)
{
    (void)m;
    fprintf(stderr, "math check mismatch %x: %x vs %x\n", what, got, want);
    exit(1);
}
u32 xbp_ticks_room(void) { return 1000; }
void xbp_ticks_add(u32 n) { xbp_ticks += n; }
u64 xbp_ticks_get(void) { return xbp_ticks; }
void xbp_ticks_set(u64 n) { xbp_ticks = n; }
void xb_tick(XbCpu *c, u32 sp) { (void)c; (void)sp; ++xbp_ticks; }
void xb_x87_stop(XbCpu *c, const char *why) { (void)c; fprintf(stderr, "%s\n", why); exit(2); }
u32 rd16(u32 a) { (void)a; exit(2); }
void wr16(u32 a, u32 v) { (void)a; (void)v; exit(2); }
u32 rd32(u32 a)
{
    u32 v;
    if (a > sizeof ram - 4) exit(2);
    memcpy(&v, ram + a, 4);
    return v;
}
void wr32(u32 a, u32 v)
{
    if (a > sizeof ram - 4) exit(2);
    memcpy(ram + a, &v, 4);
}

static u32 seed = 0xa357cf81u;
static u32 random_bits(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

static const u32 edges[] = {
    0, 0x80000000, 1, 0x80000001, 0x007fffff, 0x807fffff, 0x00800000, 0x80800000,
    0x3f800000, 0xbf800000, 0x7f7fffff, 0xff7fffff, 0x7f800000, 0xff800000,
    0x7fc01234, 0xffc01234, 0x7f800001, 0xff800001, 0x3f800001, 0x3f7fffff,
};
enum { EDGE_COUNT = sizeof edges / sizeof edges[0], CASES = 12000 };

static void inputs(u32 *v, u32 count, u32 n)
{
    for (u32 j = 0; j < count; j++) {
        u32 bits = random_bits();
        if (n < EDGE_COUNT) bits = edges[n];
        else if (n < EDGE_COUNT * (count + 1)) {
            bits = (n / EDGE_COUNT - 1 == j) ? edges[n % EDGE_COUNT] : (j % 16 % 5 == 0 ? 0x3f800000u : 0);
        } else if (n % 5) {
            bits = (bits & 0x807fffffu) | ((110u + random_bits() % 35u) << 23);
        }
        v[j] = bits;
    }
}

/* Both layouts, including all 24 summation orders. Each element is a
 * four-lane vector dot product. Check the wide result before the store. */
static int vectors(void)
{
    u32 v[32], checked = 0, refused = 0;
    for (u32 n = 0; n < CASES; ++n) {
        inputs(v, 32, n);
        for (int form = 0; form < 2; form++) {
            unsigned char order[16][4];
            for (u32 j = 0; j < 16; j++) {
                unsigned char pool[] = {0, 1, 2, 3};
                u32 rank = (n + j) % 24;
                for (u32 t = 4; t; --t) {
                    order[j][4-t] = pool[rank % t];
                    pool[rank % t] = pool[t-1];
                    rank /= t;
                }
            }
            MlMat4 m;
            ml_mat4_mul_pc53(&m, v, v + 16, form, order, 1);
            if (m.refused) {
                ++refused;
                continue;
            }
            XbCpu c = {0};
            xb_fninit(&c);
            c.fcw = 0x27f;
            for (int j = 0; j < 16; j++) {
                for (int t = 0; t < 4; t++) {
                    int k = order[j][t];
                    xb_fld32(&c, v[(j & ~3) + k]);
                    xb_fop_m32(&c, XB_FMUL, v[16 + (form ? 4*k + j%4 : 4*(j%4) + k)]);
                    if (t) {
                        xb_fop_st(&c, XB_FADD, 1, 0);
                        xb_fpop(&c);
                    }
                }
                XbF80 wide = xbp_nm_80(m.z[j]);
                if (wide.sig != c.st[c.ftop].sig || wide.se != c.st[c.ftop].se ||
                    xb_fst32(&c) != xbp_nm_bits(m.f[j]) || (u32)!!(c.fsw & XF_C1) != ml_store_up(&m, j)) {
                    fprintf(stderr, "vector mismatch %u/%d/%d\n", n, form, j);
                    return 1;
                }
                xb_fpop(&c);
                ++checked;
            }
            if ((u32)!!(c.fsw & XF_PE) != m.inexact) return 1;
        }
    }
    printf("dot products %u exact, %u matrix refusals\n", checked, refused);
    return !checked || !refused;
}

#ifdef TX_MUL
void TX_MUL(XbCpu *c);
void TX_QUAT(XbCpu *c);
enum { START = 0x10000, LENGTH = 1024, SP = START + 896, A = START + 128, B = START + 256, OUT = START + 384 };

static int compare(int quat)
{
    const XbpMathRoutine *routine = quat ? &xbp_math_d3dx_mat4_from_quat : &xbp_math_d3dx_mat4_mul;
    void (*tx)(XbCpu *) = quat ? TX_QUAT : TX_MUL;
    u32 fast = 0, fallback = 0;
    for (u32 n = 0; n < CASES; ++n) {
        u32 values[32] = {0};
        inputs(values, quat ? 4 : 32, n);
        for (int layout = 0; layout < (quat ? 3 : 5); ++layout) {
            u8 before[LENGTH], expected[LENGTH];
            memset(ram + START, 0xcc, LENGTH);
            memcpy(ram + A, values, 64);
            memcpy(ram + B, values + 16, 64);
            u32 out = layout == 0 ? OUT : layout == 1 || layout == 3 ? A : layout == 2 && !quat ? B : A + 4;
            wr32(SP + 4, out);
            wr32(SP + 8, A);
            wr32(SP + 12, layout == 3 ? A : B);
            memcpy(before, ram + START, LENGTH);
            XbCpu initial = {0};
            xb_fninit(&initial);
            initial.fcw = 0x27f;
            initial.ftop = n & 7;
            initial.fsw = n & (XF_C1 | XF_PE);
            initial.esp = SP;
            initial.esi = random_bits();
            initial.ebp = random_bits();
            initial.edi = random_bits();
            initial.ebx = random_bits();
            XbCpu ref = initial, got = initial;
            xbp_ticks = 0;
            tx(&ref);
            u64 used = xbp_ticks;
            memcpy(expected, ram + START, LENGTH);
            memcpy(ram + START, before, LENGTH);
            xbp_ticks = 0;
            if (routine->body(&got)) {
                ++fast;
                if ((!quat && layout == 4) || (n < EDGE_COUNT && !ml_f32_plain(edges[n]))) return 1;
            } else {
                ++fallback;
                if (xbp_ticks || memcmp(&got, &initial, sizeof got) || memcmp(before, ram + START, LENGTH)) return 1;
                tx(&got);
            }
            /* The ABI excludes only stale data in empty physical x87 slots. */
            if (ref.fempty != 0xff) return 1;
            memset(ref.st, 0, sizeof ref.st);
            memset(got.st, 0, sizeof got.st);
            if (xbp_ticks != used || memcmp(&got, &ref, sizeof got) || memcmp(expected, ram + START, LENGTH)) {
                fprintf(stderr, "mismatch quat=%d case=%u layout=%d status=%x/%x ticks=%llu/%llu\n",
                        quat, n, layout, got.fsw, ref.fsw, xbp_ticks, used);
                return 1;
            }
        }
    }
    printf("%s %u exact fast, %u exact fallbacks\n", quat ? "quaternion" : "matrix", fast, fallback);
    return fast < CASES || !fallback;
}
#endif

int main(void)
{
    if (vectors()) return 1;
#ifdef TX_MUL
    xbp_direct_span[START >> 12] = 4096;
    wr32(TX_TWO, 0x40000000);
    if (compare(0) || compare(1)) return 1;
#endif
    return 0;
}
