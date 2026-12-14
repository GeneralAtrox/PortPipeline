/* Private SH-2 decoder for sat_interp.c. */
#include "sat_blocks.h"
#define SR (sat_cpu_cur()->sr)
#define T_SET(v) (SR = (SR & ~1u) | ((v) ? 1u : 0u))
#define T_GET (SR & 1u)
#define SX8(v) ((u32)(s32)(s8)(v))
#define SX16(v) ((u32)(s32)(s16)(v))

static u32 fetch(u32 pc) { return code16(pc & 0xdfffffffu); }
static void set_sr(u32 v) { sh4_ldc_sr(v); }

static void div1(Ctx *x, int n, int m)
{
    u32 *Rn = &x->R[n], Rm = x->R[m], sr = SR, oq = (sr >> 8) & 1u, M = (sr >> 9) & 1u, Q = *Rn >> 31, t0, t1;
    *Rn = (*Rn << 1) | (sr & 1u);
    t0 = *Rn;
    if (oq == M) {
        *Rn -= Rm;
        t1 = *Rn > t0;
        Q = M ? (Q ? t1 : !t1) : (Q ? !t1 : t1);
    } else {
        *Rn += Rm;
        t1 = *Rn < t0;
        Q = M ? (Q ? t1 : !t1) : (Q ? !t1 : t1);
    }
    SR = (sr & ~0x301u) | (Q << 8) | (M << 9) | (u32)(Q == M);
}

static void mac_l(Ctx *x, int n, int m)
{
    fb_s64 a = (s32)rd32(x->R[n]), b;
    x->R[n] += 4;
    b = (s32)rd32(x->R[m]);
    x->R[m] += 4;
    fb_s64 acc = (fb_s64)(((fb_u64)x->mach << 32) | x->macl) + a * b;
    if (SR & 2u) { /* S: saturate to 48 bits */
        const fb_s64 hi = 0x00007fffffffffffLL, lo = -0x0000800000000000LL;
        if (acc > hi) acc = hi;
        if (acc < lo) acc = lo;
    }
    x->mach = (u32)((fb_u64)acc >> 32), x->macl = (u32)acc;
}

static void mac_w(Ctx *x, int n, int m)
{
    s32 a = (s16)rd16(x->R[n]), b;
    x->R[n] += 2;
    b = (s16)rd16(x->R[m]);
    x->R[m] += 2;
    if (SR & 2u) { /* S: 32-bit saturation on MACL, MACH bit 0 marks an overflow */
        fb_s64 acc = (fb_s64)(s32)x->macl + (fb_s64)a * b;
        if (acc > 0x7fffffffLL) acc = 0x7fffffffLL, x->mach |= 1u;
        if (acc < -0x80000000LL) acc = -0x80000000LL, x->mach |= 1u;
        x->macl = (u32)acc;
    } else {
        fb_s64 acc = (fb_s64)(((fb_u64)x->mach << 32) | x->macl) + (fb_s64)a * b;
        x->mach = (u32)((fb_u64)acc >> 32), x->macl = (u32)acc;
    }
}

/* one instruction at pc; a branch leaves its kind and target (x->tgt) and the loop runs the delay slot */
static int step(Ctx *x, u32 op, u32 pc)
{
    u32 *R = x->R;
    int n = (op >> 8) & 15, m = (op >> 4) & 15;
    u32 t;
    if (!g_pure) g_interpreted++;
    x->next = pc + 2u;
    switch (op >> 12) {
    case 0x0:
        switch (op & 0xff) {
        case 0x02: R[n] = SR; return K_NONE;
        case 0x12: R[n] = sat_cpu_cur()->gbr; return K_NONE;
        case 0x22: R[n] = g_vbr; return K_NONE;
        case 0x03: x->pr = pc + 4u; x->tgt = pc + 4u + R[n]; return K_CALL; /* bsrf */
        case 0x23: x->tgt = pc + 4u + R[n]; return K_JUMP;                  /* braf */
        case 0x08: T_SET(0); return K_NONE;
        case 0x18: T_SET(1); return K_NONE;
        case 0x28: x->mach = x->macl = 0; return K_NONE;
        case 0x09: return K_NONE;
        case 0x19: SR &= ~0x301u; return K_NONE; /* div0u */
        case 0x29: R[n] = T_GET; return K_NONE;
        case 0x0a: R[n] = x->mach; return K_NONE;
        case 0x1a: R[n] = x->macl; return K_NONE;
        case 0x2a: R[n] = x->pr; return K_NONE;
        case 0x0b: x->tgt = x->pr; return K_RET;
        case 0x1b: return K_SLEEP;
        case 0x2b: return K_RTE;
        }
        switch (op & 15) {
        case 0x4: wr8(R[0] + R[n], (u8)R[m]); return K_NONE;
        case 0x5: wr16(R[0] + R[n], (u16)R[m]); return K_NONE;
        case 0x6: wr32(R[0] + R[n], R[m]); return K_NONE;
        case 0x7: x->macl = R[n] * R[m]; return K_NONE;
        case 0xc: R[n] = SX8(rd8(R[0] + R[m])); return K_NONE;
        case 0xd: R[n] = SX16(rd16(R[0] + R[m])); return K_NONE;
        case 0xe: R[n] = rd32(R[0] + R[m]); return K_NONE;
        case 0xf: mac_l(x, n, m); return K_NONE;
        }
        return K_FAULT;
    case 0x1: wr32(R[n] + (op & 15) * 4u, R[m]); return K_NONE;
    case 0x2:
        switch (op & 15) {
        case 0x0: wr8(R[n], (u8)R[m]); return K_NONE;
        case 0x1: wr16(R[n], (u16)R[m]); return K_NONE;
        case 0x2: wr32(R[n], R[m]); return K_NONE;
        case 0x4: t = R[m]; R[n] -= 1; wr8(R[n], (u8)t); return K_NONE;
        case 0x5: t = R[m]; R[n] -= 2; wr16(R[n], (u16)t); return K_NONE;
        case 0x6: t = R[m]; R[n] -= 4; wr32(R[n], t); return K_NONE;
        case 0x7: { /* div0s */
            u32 q = R[n] >> 31, mm = R[m] >> 31;
            SR = (SR & ~0x301u) | (q << 8) | (mm << 9) | (q ^ mm);
            return K_NONE;
        }
        case 0x8: T_SET((R[n] & R[m]) == 0); return K_NONE;
        case 0x9: R[n] &= R[m]; return K_NONE;
        case 0xa: R[n] ^= R[m]; return K_NONE;
        case 0xb: R[n] |= R[m]; return K_NONE;
        case 0xc: t = R[n] ^ R[m]; T_SET(!(t >> 24 & 255) || !(t >> 16 & 255) || !(t >> 8 & 255) || !(t & 255)); return K_NONE;
        case 0xd: R[n] = (R[n] >> 16) | (R[m] << 16); return K_NONE;
        case 0xe: x->macl = (u32)(u16)R[n] * (u32)(u16)R[m]; return K_NONE;
        case 0xf: x->macl = (u32)((s32)(s16)R[n] * (s32)(s16)R[m]); return K_NONE;
        }
        return K_FAULT;
    case 0x3:
        switch (op & 15) {
        case 0x0: T_SET(R[n] == R[m]); return K_NONE;
        case 0x2: T_SET(R[n] >= R[m]); return K_NONE;
        case 0x3: T_SET((s32)R[n] >= (s32)R[m]); return K_NONE;
        case 0x4: div1(x, n, m); return K_NONE;
        case 0x5: { fb_u64 p = (fb_u64)R[n] * R[m]; x->mach = (u32)(p >> 32), x->macl = (u32)p; return K_NONE; }
        case 0x6: T_SET(R[n] > R[m]); return K_NONE;
        case 0x7: T_SET((s32)R[n] > (s32)R[m]); return K_NONE;
        case 0x8: R[n] -= R[m]; return K_NONE;
        case 0xa: { u32 a = R[n], b = R[m], tb = T_GET; R[n] = a - b - tb; T_SET(a < b || (a - b) < tb); return K_NONE; }
        case 0xb: { fb_s64 r = (fb_s64)(s32)R[n] - (s32)R[m]; R[n] = (u32)r; T_SET(r != (s32)r); return K_NONE; }
        case 0xc: R[n] += R[m]; return K_NONE;
        case 0xd: { fb_s64 p = (fb_s64)(s32)R[n] * (s32)R[m]; x->mach = (u32)((fb_u64)p >> 32), x->macl = (u32)p; return K_NONE; }
        case 0xe: { u32 a = R[n], s = a + R[m], r = s + T_GET; T_SET(s < a || r < s); R[n] = r; return K_NONE; }
        case 0xf: { fb_s64 r = (fb_s64)(s32)R[n] + (s32)R[m]; R[n] = (u32)r; T_SET(r != (s32)r); return K_NONE; }
        }
        return K_FAULT;
    case 0x4:
        if ((op & 15) == 0xf) { mac_w(x, n, m); return K_NONE; }
        switch (op & 0xff) {
        case 0x00: T_SET(R[n] >> 31); R[n] <<= 1; return K_NONE;
        case 0x01: T_SET(R[n] & 1); R[n] >>= 1; return K_NONE;
        case 0x02: R[n] -= 4; wr32(R[n], x->mach); return K_NONE;
        case 0x03: R[n] -= 4; wr32(R[n], SR); return K_NONE;
        case 0x04: T_SET(R[n] >> 31); R[n] = (R[n] << 1) | (R[n] >> 31); return K_NONE;
        case 0x05: T_SET(R[n] & 1); R[n] = (R[n] >> 1) | (R[n] << 31); return K_NONE;
        case 0x06: x->mach = rd32(R[n]); R[n] += 4; return K_NONE;
        case 0x07: t = rd32(R[n]); R[n] += 4; set_sr(t); return K_NONE;
        case 0x08: R[n] <<= 2; return K_NONE;
        case 0x09: R[n] >>= 2; return K_NONE;
        case 0x0a: x->mach = R[n]; return K_NONE;
        case 0x0b: x->pr = pc + 4u; x->tgt = R[n]; return K_CALL; /* jsr */
        case 0x0e: set_sr(R[n]); return K_NONE;
        case 0x10: R[n] -= 1; T_SET(R[n] == 0); return K_NONE;
        case 0x11: T_SET((s32)R[n] >= 0); return K_NONE;
        case 0x12: R[n] -= 4; wr32(R[n], x->macl); return K_NONE;
        case 0x13: R[n] -= 4; wr32(R[n], sat_cpu_cur()->gbr); return K_NONE;
        case 0x15: T_SET((s32)R[n] > 0); return K_NONE;
        case 0x16: x->macl = rd32(R[n]); R[n] += 4; return K_NONE;
        case 0x17: sat_cpu_cur()->gbr = rd32(R[n]); R[n] += 4; return K_NONE;
        case 0x18: R[n] <<= 8; return K_NONE;
        case 0x19: R[n] >>= 8; return K_NONE;
        case 0x1a: x->macl = R[n]; return K_NONE;
        case 0x1b: { u8 b = rd8(R[n]); T_SET(b == 0); wr8(R[n], (u8)(b | 0x80u)); return K_NONE; }
        case 0x1e: sat_cpu_cur()->gbr = R[n]; return K_NONE;
        case 0x20: T_SET(R[n] >> 31); R[n] <<= 1; return K_NONE;
        case 0x21: T_SET(R[n] & 1); R[n] = (u32)((s32)R[n] >> 1); return K_NONE;
        case 0x22: R[n] -= 4; wr32(R[n], x->pr); return K_NONE;
        case 0x23: R[n] -= 4; wr32(R[n], g_vbr); return K_NONE;
        case 0x24: t = T_GET; T_SET(R[n] >> 31); R[n] = (R[n] << 1) | t; return K_NONE;
        case 0x25: t = T_GET; T_SET(R[n] & 1); R[n] = (R[n] >> 1) | (t << 31); return K_NONE;
        case 0x26: x->pr = rd32(R[n]); R[n] += 4; return K_NONE;
        case 0x27: g_vbr = rd32(R[n]); R[n] += 4; return K_NONE;
        case 0x28: R[n] <<= 16; return K_NONE;
        case 0x29: R[n] >>= 16; return K_NONE;
        case 0x2a: x->pr = R[n]; return K_NONE;
        case 0x2b: x->tgt = R[n]; return K_JUMP; /* jmp */
        case 0x2e: g_vbr = R[n]; return K_NONE;
        }
        return K_FAULT;
    case 0x5: R[n] = rd32(R[m] + (op & 15) * 4u); return K_NONE;
    case 0x6:
        switch (op & 15) {
        case 0x0: R[n] = SX8(rd8(R[m])); return K_NONE;
        case 0x1: R[n] = SX16(rd16(R[m])); return K_NONE;
        case 0x2: R[n] = rd32(R[m]); return K_NONE;
        case 0x3: R[n] = R[m]; return K_NONE;
        case 0x4: t = SX8(rd8(R[m])); if (n != m) R[m] += 1; R[n] = t; return K_NONE;
        case 0x5: t = SX16(rd16(R[m])); if (n != m) R[m] += 2; R[n] = t; return K_NONE;
        case 0x6: t = rd32(R[m]); if (n != m) R[m] += 4; R[n] = t; return K_NONE;
        case 0x7: R[n] = ~R[m]; return K_NONE;
        case 0x8: R[n] = (R[m] & 0xffff0000u) | ((R[m] & 0xff) << 8) | ((R[m] >> 8) & 0xff); return K_NONE;
        case 0x9: R[n] = (R[m] << 16) | (R[m] >> 16); return K_NONE;
        case 0xa: { u32 b = R[m], tb = T_GET; R[n] = 0u - b - tb; T_SET(b != 0 || tb); return K_NONE; }
        case 0xb: R[n] = 0u - R[m]; return K_NONE;
        case 0xc: R[n] = R[m] & 0xffu; return K_NONE;
        case 0xd: R[n] = R[m] & 0xffffu; return K_NONE;
        case 0xe: R[n] = SX8(R[m]); return K_NONE;
        case 0xf: R[n] = SX16(R[m]); return K_NONE;
        }
        return K_FAULT;
    case 0x7: R[n] += SX8(op & 0xff); return K_NONE;
    case 0x8: {
        u32 d = op & 15, s8d = SX8(op & 0xff);
        switch ((op >> 8) & 15) {
        case 0x0: wr8(R[m] + d, (u8)R[0]); return K_NONE;
        case 0x1: wr16(R[m] + d * 2u, (u16)R[0]); return K_NONE;
        case 0x4: R[0] = SX8(rd8(R[m] + d)); return K_NONE;
        case 0x5: R[0] = SX16(rd16(R[m] + d * 2u)); return K_NONE;
        case 0x8: T_SET(R[0] == s8d); return K_NONE;
        case 0x9: if (T_GET) x->next = pc + 4u + s8d * 2u; return K_NONE;  /* bt */
        case 0xb: if (!T_GET) x->next = pc + 4u + s8d * 2u; return K_NONE; /* bf */
        case 0xd: x->tgt = T_GET ? pc + 4u + s8d * 2u : pc + 4u; return K_JUMP;  /* bt/s */
        case 0xf: x->tgt = !T_GET ? pc + 4u + s8d * 2u : pc + 4u; return K_JUMP; /* bf/s */
        }
        return K_FAULT;
    }
    case 0x9: R[n] = SX16(code16(pc + 4u + (op & 0xff) * 2u)); return K_NONE;
    case 0xa: x->tgt = pc + 4u + (u32)(((s32)(op << 20)) >> 19); return K_JUMP; /* bra */
    case 0xb: x->pr = pc + 4u; x->tgt = pc + 4u + (u32)(((s32)(op << 20)) >> 19); return K_CALL; /* bsr */
    case 0xc: {
        u32 d = op & 0xff, gbr = sat_cpu_cur()->gbr;
        switch ((op >> 8) & 15) {
        case 0x0: wr8(gbr + d, (u8)R[0]); return K_NONE;
        case 0x1: wr16(gbr + d * 2u, (u16)R[0]); return K_NONE;
        case 0x2: wr32(gbr + d * 4u, R[0]); return K_NONE;
        case 0x3: return K_TRAP;
        case 0x4: R[0] = SX8(rd8(gbr + d)); return K_NONE;
        case 0x5: R[0] = SX16(rd16(gbr + d * 2u)); return K_NONE;
        case 0x6: R[0] = rd32(gbr + d * 4u); return K_NONE;
        case 0x7: R[0] = ((pc + 4u) & ~3u) + d * 4u; return K_NONE; /* mova */
        case 0x8: T_SET((R[0] & d) == 0); return K_NONE;
        case 0x9: R[0] &= d; return K_NONE;
        case 0xa: R[0] ^= d; return K_NONE;
        case 0xb: R[0] |= d; return K_NONE;
        case 0xc: T_SET((rd8(gbr + R[0]) & d) == 0); return K_NONE;
        case 0xd: wr8(gbr + R[0], (u8)(rd8(gbr + R[0]) & d)); return K_NONE;
        case 0xe: wr8(gbr + R[0], (u8)(rd8(gbr + R[0]) ^ d)); return K_NONE;
        case 0xf: wr8(gbr + R[0], (u8)(rd8(gbr + R[0]) | d)); return K_NONE;
        }
        return K_FAULT;
    }
    case 0xd:
        R[n] = code32(((pc + 4u) & ~3u) + (op & 0xff) * 4u);
        if (SAT_G(literal)) R[n] = SAT_G(literal)(R[n]);
        return K_NONE;
    case 0xe: R[n] = SX8(op & 0xff); return K_NONE;
    }
    return K_FAULT; /* 0xf...: FPU, absent on the SH-2 */
}


/* TRAPA has no delay slot. Save the following PC and SR below R15.
 * The retail BIOS routes unused software vectors 32..63 to RTE / NOP
 * (0600094a). The kit leaves those slots zero until a game installs one.
 * A handler runs in this context so all register changes survive its RTE. */
static int default_vector(u32 vec, u32 dst)
{
    return !dst && (g_vbr == 0x06000000u || g_vbr == 0x06000400u) && vec >= 32u && vec < 64u;
}

/* The default RTE leaves its exception frame in RAM, with SP unchanged.
 * Test the vector on every execution. A custom handler needs the live CPU. */
int sat_default_trapa(u32 vec, u32 pc, u32 sp, u32 sr)
{
    if (!default_vector(vec, sat_peek32(g_vbr + vec * 4u))) return 0;
    if (rd32(g_vbr + vec * 4u)) return 0;
    wr32(sp - 4u, sr);
    wr32(sp - 8u, pc + 2u);
    return 1;
}

static int trap(Ctx *x, u32 pc, u32 op)
{
    u32 vec = op & 255u, dst = rd32(g_vbr + vec * 4u);
    int empty = default_vector(vec, dst);
    if (!empty && !sat_fallback_ok(dst)) return 0;
    wr32(x->R[15] - 4u, SR);
    wr32(x->R[15] - 8u, pc + 2u);
    if (empty) {
        /* The default handler immediately pops both words. */
        x->next = pc + 2u;
    } else {
        x->R[15] -= 8u;
        x->next = dst;
    }
    return empty ? 1 : 2;
}
