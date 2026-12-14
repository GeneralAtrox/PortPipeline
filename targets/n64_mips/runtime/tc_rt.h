#ifndef TC_RT_H
#define TC_RT_H
#include <stdint.h>
typedef uint64_t u64;
typedef uint32_t u32;
typedef int64_t s64;
typedef int32_t s32;

typedef struct {
    u64 tag, lo[2], mask;
    int present;
} TlbEntry;

typedef struct {
    TlbEntry tlb[32];
    u64 r[32], f[32], cp[32], hi, lo, call_step;
    u32 fcsr, pc, reserved, budget, fault, ticks;
} Cpu;

typedef void (*Entry)(Cpu *);
extern Entry const programs[];
extern const unsigned program_count;
static inline u64 sx(u64 x) { return (u64)(s64)(s32)x; }
static inline u64 word(u64 x) { return x & UINT32_MAX; }
u32 tc_translate(Cpu *c, u32 addr, int store);
void tc_tlb(Cpu *c, u32 op);
void tc_tick(Cpu *c);
void tc_cp_write(Cpu *c, u32 index, u64 value);
#define wr32(a,v) wr(c,(a),4,(v))
void tc_reset(u32 start, u32 end);
void tc_seed(u32 address, u32 value);
void tc_report(void);
void tc_call(Cpu *c, u32 target);
u64 rd(Cpu *c, u32 address, u32 size);
void wr(Cpu *c, u32 address, u32 size, u64 value);
u64 reserve(Cpu *c, u32 addr, u32 size);
u64 conditional(Cpu *c, u32 addr, u32 size, u64 value);
u64 fp_get(const Cpu *c, u32 reg, u32 bits);
void fp_set(Cpu *c, u32 reg, u32 bits, u64 value);
void mips_fp(Cpu *c, u32 fmt, u32 t, u32 s, u32 d, u32 op);
u32 mips_trunc_w_s(float x);
u32 mips_cvt_w_s(float x, u32 mode);
u32 mips_trunc_w_d(double x);
u32 mips_cvt_w_d(double x, u32 mode);
void mips_div32(Cpu *c, u64 a, u64 b);
void mips_divu32(Cpu *c, u64 a, u64 b);
void mips_ddiv64(Cpu *c, u64 a, u64 b);
void mips_ddivu64(Cpu *c, u64 a, u64 b);
void mips_mult(Cpu *c, u64 a, u64 b, int wide, int uns);
u64 mips_add(Cpu *c, u64 a, u64 b, int wide, int sub);
u64 mips_lwl(Cpu *c, u32 a, u64 b);
u64 mips_lwr(Cpu *c, u32 a, u64 b);
u64 mips_ldl(Cpu *c, u32 a, u64 b);
u64 mips_ldr(Cpu *c, u32 a, u64 b);
void mips_swl(Cpu *c, u32 a, u64 b);
void mips_swr(Cpu *c, u32 a, u64 b);
void mips_sdl(Cpu *c, u32 a, u64 b);
void mips_sdr(Cpu *c, u32 a, u64 b);
#endif
