/* MC68000 internal clocks beyond the shared core's bus cycles.
   Nearest existing: sat_m68k_g*.c counts transfers and some internal cycles.
   Both paths use these deltas. The block compiler evaluates the static part
   at build time. See M68000 User's Manual section 8, Musashi m68k_in.c. */
static inline int m68k_extra_clocks(unsigned op)
{
    unsigned g = op >> 12, m = op >> 3 & 7, ea = op & 63;
    unsigned f = op >> 6 & 7, sz = f & 3;
    int index = m == 6 || ea == 59;
    int cost = m == 4 || index ? 2 : 0;
    switch (g) {
    case 0:
        if ((op & 256) || (op >> 9) == 4) {
            if (m == 1) return 0; /* MOVEP */
            /* The shared bit operation already adds two on modification. */
            if (m) return cost - (sz ? 2 : 0);
            return sz == 2 ? 4 : 2;
        }
        if (ea == 60) return 12; /* CCR/SR */
        if (!m && sz == 2) return op >> 9 == 6 || op >> 9 == 1 ? 2 : 4;
        return cost;
    case 1: case 2: case 3:
        return cost + (f == 6 ? 2 : 0); /* MOVE destination predecrement overlaps */
    case 4:
        if (op == 0x4afc || (op & 0xfff0) == 0x4e40) return 0;
        if (f == 7 || (op & 0xffc0) == 0x4840) return index ? 4 : 0; /* LEA, PEA */
        if (f == 6) return cost + 6; /* CHK */
        if ((op & 0xff80) == 0x4e80) {
            if (m == 2) return 4;
            if (ea == 57) return 0;
            return index ? 6 : 2;
        }
        if ((op & 0xfb80) == 0x4880)
            return (op & 1024 ? 4 : 0) + (index ? 2 : 0);
        if ((op >> 8) == 0x4e) {
            if (op == 0x4e70) return 128;
            if (op == 0x4e72) return -4;
            return op == 0x4e73 || op == 0x4e75 || op == 0x4e77 ? 4 : 0;
        }
        if ((op & 0xffc0) == 0x40c0) return cost + (m ? 4 : 2);
        if ((op & 0xfdc0) == 0x44c0) return cost + 8;
        if ((op & 0xffc0) == 0x4800) return cost + (m ? 0 : 2);
        if ((op >> 8) == 0x4a) return cost + (m && sz == 3 ? 2 : 0);
        return cost + (!m && sz == 2 ? 2 : 0);
    case 5:
        if (sz == 3) return m >= 2 ? cost + 4 : 0;
        return m == 1 || (!m && sz == 2) ? 4 : cost;
    case 6:
        if ((op >> 8) == 0x61) return op & 255 ? 6 : 2;
        return op & 255 ? 4 : 0;
    case 8: case 12:
        if (sz == 3) return cost;
        if (f >= 4 && m < 2) return 2; /* EXG, ABCD, SBCD */
        break;
    case 9: case 13:
        if (f == 3) return cost + 4;
        if (f >= 4 && f != 7 && m < 2) return m ? 2 : sz == 2 ? 4 : 0;
        break;
    case 11:
        if (f == 6 && !m) return 4; /* EOR.L Dn,Dn: 8 including fetch (table 8-4) */
        return cost + (sz == 3 || f == 2 ? 2 : 0);
    case 14:
        return sz == 3 ? cost : sz == 2 ? 4 : 2;
    default: return 0;
    }
    if (f == 2 || f == 7) return cost + (m < 2 || ea == 60 ? 4 : 2);
    return cost;
}

#ifndef GEN_CLOCK_TABLE
static inline int condition_clocks(u32 op)
{
    if ((op & 0xf0c0) == 0x50c0) {
        int yes = cond(op >> 8 & 15);
        if ((op & 56) == 8 && !yes) return m68k.d[op & 7] & 65535 ? -2 : 2;
        if (!(op & 56) && yes) return 2;
    }
    if ((op & 0xf0ff) == 0x6000 && (op >> 8) != 0x61 && !cond(op >> 8 & 15)) return 4;
    return 0;
}

static inline unsigned mul_clocks(u32 op, u32 src)
{
    if (op & 256) src ^= src << 1;
    unsigned clocks = 34; /* 38 including opcode fetch */
    for (src &= 65535; src; src &= src - 1) clocks += 2;
    return clocks;
}

/* Restoring divide timing (68000, WinUAE newcpu_common.cpp). Count
   non-carry trials and restores, or zero bits in the signed quotient.
   Excludes opcode fetch. The caller handles the zero divisor trap. */
static inline unsigned div_clocks(u32 op, u32 d, u32 s)
{
    if (op & 256) {
        unsigned neg = d >> 31, den = (unsigned)abs((s16)s);
        unsigned q = (neg ? 0u-d : d) / den;
        if (q >= 65536) return 12 + 2*neg;
        unsigned cycles = 118 + 2*neg;
        if ((s16)s > 0) cycles = neg ? cycles+2 : cycles-2;
        for (unsigned bit=2; bit<=32768; bit*=2)
            if (!(q & bit)) cycles += 2;
        return cycles;
    }
    if (d >> 16 >= s) return 6;
    unsigned cycles = 72;
    for (int bit=15; bit; --bit) {
        u64 shifted = (u64)d * 2;
        if (shifted <= 0xffffffffu) cycles += shifted < (s << 16) ? 4 : 2;
        d = (u32)(shifted >= (s << 16) ? shifted - (s << 16) : shifted);
    }
    return cycles;
}

static inline void gen_exception(int vector)
{
    /* exception() includes 20 stack/vector bus clocks on top of 34.
       Opcode fetch has already been charged. */
    exception(vector);
    m68k.cyc -= vector == 5 ? 20 : 24;
}

static inline int privileged_op(u32 op)
{
    return (op & 0xffc0) == 0x46c0 || op == 0x007c || op == 0x027c || op == 0x0a7c ||
           (op & 0xfff0) == 0x4e60 || op == 0x4e70 || op == 0x4e72 || op == 0x4e73;
}
#endif
