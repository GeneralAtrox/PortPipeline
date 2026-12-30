#ifndef TC_RT_H
#define TC_RT_H
#include <stdint.h>
typedef uint64_t u64;
typedef uint32_t u32;
typedef int64_t s64;
typedef int32_t s32;

/* One 128-bit value, x or lane 0 lowest. */
typedef union {
    u64 d[2];
    u32 w[4];
    s32 sw[4];
    uint16_t h[8];
    int16_t sh[8];
    uint8_t b[16];
    int8_t sb[16];
} Q128;

/* r[] and rh[] are the low and high halves of a general register; hi1 and lo1 the second pipeline's pair. */
typedef struct {
    u64 r[32], rh[32], hi, lo, hi1, lo1;
    Q128 vf[33];                       /* 32: the VU0 accumulator */
    u32 f[32], acc, fcsr, sa, status;
    u32 vi[16], q, vfi, rnd, vstatus, mac, clip;
    u32 pc, budget, fault;
} Cpu;

typedef void (*Entry)(Cpu *);
extern Entry const programs[];
extern const unsigned program_count;
static inline u64 sx(u64 x) { return (u64)(s64)(s32)(u32)x; }
static inline u64 word(u64 x) { return x & UINT32_MAX; }

void tc_reset(u32 start, u32 end);
void tc_seed(u32 address, u32 value);
void tc_answer(int device, u64 lo, u64 hi);
void tc_report(void);
void tc_call(Cpu *c, u32 target);
void tc_tail(Cpu *c, u32 target);
void tc_interrupts(Cpu *c, int enable);
u64 rd(Cpu *c, u32 address, u32 size);
void wr(Cpu *c, u32 address, u32 size, u64 value);
#define wr32(a,v) wr(c,(a),4,(v))
Q128 rdq(Cpu *c, u32 address);
void wrq(Cpu *c, u32 address, Q128 value);

/* Integer unit. pipe 1 is HI1/LO1. */
void mips_div32(Cpu *c, u64 a, u64 b);
void mips_divu32(Cpu *c, u64 a, u64 b);
void ee_div(Cpu *c, int pipe, int uns, u64 a, u64 b);
void ee_mult(Cpu *c, int pipe, int uns, u32 d, u64 a, u64 b);
void ee_madd(Cpu *c, int pipe, int uns, u32 d, u64 a, u64 b);
u64 mips_add(Cpu *c, u64 a, u64 b, int wide, int sub);
u64 mips_lwl(Cpu *c, u32 a, u64 b);
u64 mips_lwr(Cpu *c, u32 a, u64 b);
u64 mips_ldl(Cpu *c, u32 a, u64 b);
u64 mips_ldr(Cpu *c, u32 a, u64 b);
void mips_swl(Cpu *c, u32 a, u64 b);
void mips_swr(Cpu *c, u32 a, u64 b);
void mips_sdl(Cpu *c, u32 a, u64 b);
void mips_sdr(Cpu *c, u32 a, u64 b);
Q128 ee_get(const Cpu *c, u32 reg);
void ee_set(Cpu *c, u32 reg, Q128 value);

/* Parallel integer instructions: "name" as the instruction, registers d, s, t. */
#define EE3(name) void ee_##name(Cpu *c, u32 d, u32 s, u32 t);
#include "ee_mmi.inc"
#undef EE3
void ee_shift(Cpu *c, u32 d, u32 t, u32 n, int kind, int bits);
void ee_pmfhl(Cpu *c, u32 d, u32 kind);
void ee_pmthl(Cpu *c, u32 s);

/* COP1: bits in, bits out, the flags in fcsr. */
#define EE_BIG 0x7fffffffu
#define EE_OVER 8u
#define EE_UNDER 4u
u32 ps_add(u32 a, u32 b, u32 *flags);
u32 ps_mul(u32 a, u32 b, u32 *flags);
u32 ps_div(u32 a, u32 b);
u32 ps_sqrt(u32 a);
u32 ps_to_int(u32 a, u32 fraction);
u32 ps_from_int(u32 a, u32 fraction);
int ps_compare(u32 a, u32 b);
u32 ps_pick(u32 a, u32 b, int larger);
u32 ee_add(Cpu *c, u32 a, u32 b);
u32 ee_sub(Cpu *c, u32 a, u32 b);
u32 ee_mul(Cpu *c, u32 a, u32 b);
u32 ee_mac(Cpu *c, u32 a, u32 b, int sub);
u32 ee_fdiv(Cpu *c, u32 a, u32 b);
u32 ee_sqrt(Cpu *c, u32 b);
u32 ee_rsqrt(Cpu *c, u32 a, u32 b);
u32 ee_clear(Cpu *c, u32 bits);
void ee_condition(Cpu *c, int truth);

/* VU0 macro mode. src: 0 vector t, 1-4 one lane of t, 5 Q, 6 I. mask: x is 8. target 32: the accumulator. */
enum { VU_ADD, VU_SUB, VU_MADD, VU_MSUB, VU_MUL, VU_MAX, VU_MIN };
enum { VU_DIV, VU_SQRT, VU_RSQRT };
void vu_arith(Cpu *c, int kind, u32 target, u32 mask, u32 s, u32 t, int src);
void vu_outer(Cpu *c, u32 target, u32 s, u32 t, int subtract);
void vu_ftoi(Cpu *c, u32 t, u32 mask, u32 s, u32 fraction);
void vu_itof(Cpu *c, u32 t, u32 mask, u32 s, u32 fraction);
void vu_abs(Cpu *c, u32 t, u32 mask, u32 s);
void vu_move(Cpu *c, u32 t, u32 mask, u32 s, u32 rotate);
void vu_clip(Cpu *c, u32 s, u32 t);
void vu_divide(Cpu *c, int kind, u32 a, u32 b);
void vu_set_vi(Cpu *c, u32 d, u32 value);
void vu_from_vi(Cpu *c, u32 t, u32 mask, u32 s);
u64 vu_cfc(const Cpu *c, u32 reg);
void vu_ctc(Cpu *c, u32 reg, u64 value);
#endif
