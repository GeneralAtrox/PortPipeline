/* SCU DSP, private to sat_scu.c. Execute a submitted program synchronously, like
 * level DMA. Each arithmetic word samples the old multiplier inputs, ALU inputs
 * and RAM counters before committing parallel X, Y and D1 moves.
 * Sega SCU User's Manual, chapters 3 and 4. */
typedef struct {
    u32 code[256], md[4][64], ct[4], pc, host, status;
    u32 x, y, ra, wa, top, lop;
    u64 a, p;
} ScuDsp;
static ScuDsp dsp;
#define DSP_MASK 0xffffffffffffULL
enum { DSP_C = 1 << 20, DSP_Z = 1 << 21, DSP_S = 1 << 22, DSP_E = 1 << 18 };

static int dsp_cond(u32 c)
{
    u32 mask = (c & 1u ? DSP_Z : 0u) | (c & 2u ? DSP_S : 0u) | (c & 4u ? DSP_C : 0u);
    /* T0 (DMA busy) clears by the next instruction in the synchronous model. */
    return !(c & 64u) || ((dsp.status & mask) != 0) == ((c & 32u) != 0);
}

static u64 dsp_alu(u32 op)
{
    u32 a = (u32)dsp.a, p = (u32)dsp.p, carry = 0;
    u64 v, mask = 0xffffffffu;
    switch (op) {
    case 1: v = a & p; break;
    case 2: v = a | p; break;
    case 3: v = a ^ p; break;
    case 4: v = (u64)a + p; carry = (u32)(v >> 32); break;
    case 5: v = a - p; carry = a < p; break;
    case 6: v = dsp.a + dsp.p; mask = DSP_MASK; carry = (u32)(v >> 48); break;
    case 8: v = (u32)((s32)a >> 1); carry = a & 1u; break;
    case 9: v = (a >> 1) | (a << 31); carry = a & 1u; break;
    case 10: v = a << 1; carry = a >> 31; break;
    case 11: v = (a << 1) | (a >> 31); carry = a >> 31; break;
    case 15: v = (a << 8) | (a >> 24); carry = (a >> 24) & 1u; break;
    default: return dsp.a;
    }
    v &= mask;
    dsp.status = (dsp.status & DSP_E) | (v == 0 ? DSP_Z : 0u) | (v > (mask >> 1) ? DSP_S : 0u) | (carry << 20);
    return (dsp.a & ~mask) | v;
}

static u32 dsp_get(u32 src, u32 *inc)
{
    u32 bank = src & 3u;
    if (src & 4u) *inc |= 1u << bank;
    return dsp.md[bank][dsp.ct[bank]];
}

static void dsp_inc(u32 inc)
{
    for (u32 i = 0; i < 4; i++)
        if (inc & (1u << i)) dsp.ct[i] = (dsp.ct[i] + 1u) & 63u;
}

static void dsp_put(u32 dst, u32 v)
{
    switch (dst) {
    case 0: case 1: case 2: case 3:
        dsp.md[dst][dsp.ct[dst]] = v;
        dsp.ct[dst] = (dsp.ct[dst] + 1u) & 63u;
        break;
    case 4: dsp.x = v; break;
    case 5: dsp.p = (u64)(s32)v & DSP_MASK; break;
    case 6: dsp.ra = v; break;
    case 7: dsp.wa = v; break;
    case 10: dsp.lop = v & 0xfffu; break;
    case 11: dsp.top = v & 255u; break;
    case 12: case 13: case 14: case 15: dsp.ct[dst - 12] = v & 63u; break;
    }
}

static void dsp_parallel(u32 w)
{
    u64 alu = dsp_alu(w >> 26), mul = (u64)((long long)(s32)dsp.x * (s32)dsp.y);
    u32 inc = 0, x = (w >> 23) & 7u, y = (w >> 17) & 7u;
    u32 d = (w >> 12) & 3u, v = (u32)(s32)(s8)w;
    if (x & 4u) dsp.x = dsp_get(w >> 20, &inc);
    if ((x & 3u) == 2u) dsp.p = mul & DSP_MASK;
    if ((x & 3u) == 3u) dsp.p = (u64)(s32)dsp_get(w >> 20, &inc) & DSP_MASK;
    if (y & 4u) dsp.y = dsp_get(w >> 14, &inc);
    if ((y & 3u) == 1u) dsp.a = 0;
    if ((y & 3u) == 2u) dsp.a = alu;
    if ((y & 3u) == 3u) dsp.a = (u64)(s32)dsp_get(w >> 14, &inc) & DSP_MASK;
    if (d == 3u) {
        u32 src = w & 15u;
        v = src < 8u ? dsp_get(src, &inc) : src == 10u ? (u32)(alu >> 16) : (u32)alu;
    }
    dsp_inc(inc);
    if (d & 1u) dsp_put((w >> 8) & 15u, v);
}

static void dsp_dma(u32 w)
{
    u32 inc = 0, bank = (w >> 8) & 7u, write = w & 0x1000u;
    u32 n = ((w & 0x2000u) ? dsp_get(w, &inc) : w) & 255u;
    u32 addr = ((write ? dsp.wa : dsp.ra) << 2) & 0x07ffffffu;
    u32 add = add_value(w >> 15);
    dsp_inc(inc);
    if (bank > 4u || (write && bank == 4u)) return;
    if (!n) n = 256;
    for (u32 i = 0; i < n; i++) {
        u32 *word = bank == 4u ? &dsp.code[i] : &dsp.md[bank][(dsp.ct[bank] + i) & 63u];
        if (write) dma_put(&addr, *word, add);
        else {
            *word = sat_dma_rd32(addr);
            addr += add ? 4u : 0u;
        }
    }
    if (!(w & 0x4000u)) {
        if (write) dsp.wa = addr >> 2;
        else dsp.ra = addr >> 2;
    }
}

static void dsp_run(void)
{
    u32 jump = 256, repeat = 0;
    for (u32 step = 0; step < 1048576u; step++) {
        u32 pc = dsp.pc, w = dsp.code[pc];
        dsp.pc = jump < 256u ? jump : (pc + 1u) & 255u;
        jump = 256;
        if (repeat) {
            if (dsp.lop) dsp.lop--, dsp.pc = pc;
            else repeat = 0;
        }
        switch (w >> 28) {
        case 0: case 1: case 2: case 3: dsp_parallel(w); break;
        case 8: case 9: case 10: case 11:
            if (dsp_cond(w >> 19)) {
                u32 dst = (w >> 26) & 15u;
                u32 v = (w & (1u << 25)) ? (u32)((s32)(w << 13) >> 13) : (u32)((s32)(w << 7) >> 7);
                if (dst == 12u) dsp.top = (pc + 2u) & 255u, jump = v & 255u;
                else dsp_put(dst, v);
            }
            break;
        case 12: dsp_dma(w); break;
        case 13: if (dsp_cond(w >> 19)) jump = w & 255u; break;
        case 14:
            if (w & (1u << 27)) repeat = 1;
            else if (dsp.lop) dsp.lop--, jump = dsp.top;
            break;
        case 15:
            if (w & (1u << 27)) dsp.status |= DSP_E, sat_scu_raise(5);
            return;
        }
    }
    port_log("scu: DSP instruction limit at %02x\n", dsp.pc);
}

static u32 dsp_read(u32 o)
{
    if (o == 0x80u) {
        u32 v = dsp.status | dsp.pc;
        dsp.status &= ~(u32)DSP_E;
        return v;
    }
    if (o == 0x8cu) {
        u32 v = dsp.md[dsp.host >> 6][dsp.host & 63u];
        dsp.host = (dsp.host + 1u) & 255u;
        return v;
    }
    return 0;
}

static void dsp_write(u32 o, u32 v)
{
    switch (o) {
    case 0x80:
        if (v & 0x8000u) dsp.pc = v & 255u;
        if (v & 0x10000u) dsp_run();
        break;
    case 0x84: dsp.code[dsp.pc] = v; dsp.pc = (dsp.pc + 1u) & 255u; break;
    case 0x88: dsp.host = v & 255u; break;
    case 0x8c: dsp.md[dsp.host >> 6][dsp.host & 63u] = v; dsp.host = (dsp.host + 1u) & 255u; break;
    }
}

