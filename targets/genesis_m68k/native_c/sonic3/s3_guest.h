/* Steps the package's non-leaf routines are made of. Every value lives in the guest's registers and memory, and the
 * condition codes are the 68000's at every point where an interrupt can save them. Addresses are the cartridge's.
 *
 * Nearest existing: gen_native.h - the kit's own steps, which know no instruction. */
#pragma once
#include "gen_native.h"

enum { BYTE, WORD, LONG }; /* sizes as the ALU helpers take them */
#define D m68k.d
#define A m68k.a
#define AT(low) (0xFFFF0000u | (low)) /* work RAM as the guest's short addresses name it */
#define VDP_CONTROL 0xC00004u
#define VDP_DATA 0xC00000u
#define Z80_BUS 0xA11100u

#define GAME_MODE AT(0xF600)
#define VINT_ROUTINE AT(0xF62A)
#define WATER AT(0xF730)
#define ZONE_ACT AT(0xFE10)
#define TWO_PLAYER AT(0xFFD8)
#define SCREEN_HALF AT(0xEF3C)

static inline u32 rb(u32 a) { return gen_load(a, 1); }
static inline u32 rw(u32 a) { return gen_load(a, 2); }
static inline u32 rl(u32 a) { return gen_load(a, 4); }
static inline void wb(u32 a, u32 v) { gen_store(a, 1, v); }
static inline void ww(u32 a, u32 v) { gen_store(a, 2, v); }
static inline void wl(u32 a, u32 v) { gen_store(a, 4, v); }
static inline u32 low(u32 v) { return v & 0xFFFF; }
static inline u32 extend(u32 v) { return (u32)(s32)(s16)v; }
static inline void setb(u32 *r, u32 v) { *r = (*r & ~0xFFu) | (v & 0xFF); }
static inline void setw(u32 *r, u32 v) { *r = (*r & ~0xFFFFu) | (v & 0xFFFF); }
static inline u32 next_word(u32 *a) { u32 v = rw(*a); *a += 2; return v; }

/* The condition codes of a move or test, a compare, and arithmetic on a register's low word */
static inline void tested(u32 v, int size) { alu_logic(v, size); }
static inline void compared(u32 d, u32 s, int size) { alu_cmp(s & m_mask[size], d & m_mask[size], size); }
static inline void addw(u32 *r, u32 v) { setw(r, alu_add(low(v), low(*r), WORD, 0, 0)); }
static inline void subw(u32 *r, u32 v) { setw(r, alu_sub(low(v), low(*r), WORD, 0, 0)); }
static inline void bit_tested(u32 set) { m68k.sr = (u16)((m68k.sr & ~FZ) | (set ? 0 : FZ)); }
static inline void quick(int r, u32 v) { D[r] = v; tested(v, LONG); } /* MOVEQ */

/* A run of instructions that always takes the same clocks */
#define RUN(from, to, clocks) if (gen_run(from, to, clocks) && (gen_native_charge(clocks), 1))

/* What decides the next run, read when the interrupt due before it is over. Only the run's first instruction may read
 * something an interrupt can change, or a branch could go another way than it was named here. */
static inline u32 byte_at(u32 pc, u32 a) { gen_sync(pc); return rb(a); }
static inline u32 word_at(u32 pc, u32 a) { gen_sync(pc); return rw(a); }

static inline void call(u32 site, u32 target)
{
    m68k.pc = site;
    gen_call(target);
}

static inline void observe(u32 pc)
{
    gen_sync(pc);
    gen_observe(pc);
}

static inline void rts(u32 pc)
{
    gen_sync(pc);
    gen_native_charge(16);
    gen_return();
}

static inline void jump(u32 pc, u32 clocks, u32 target)
{
    gen_sync(pc);
    gen_native_charge(clocks);
    gen_leave(target);
}

/* MOVE #mask,SR. The next step takes what it lets through. */
static inline void interrupts(u32 pc, u32 sr)
{
    gen_sync(pc);
    gen_native_charge(16);
    set_sr(sr);
}

/* One MOVE to a device */
static inline void device(u32 pc, u32 clocks, u32 a, int bytes, u32 v)
{
    gen_sync(pc);
    gen_native_charge(clocks);
    gen_device_wr(a, bytes, v);
    tested(v, bytes == 4 ? LONG : bytes == 2 ? WORD : BYTE);
}

/* MOVE.w #n,-(sp) and the MOVEM pushes store upwards from the new stack pointer. */
static inline void push(u32 pc, u32 clocks, u32 bytes)
{
    gen_sync(pc);
    gen_native_charge(clocks);
    A[7] -= bytes;
}
static inline void pop(u32 pc, u32 clocks, u32 bytes)
{
    gen_sync(pc);
    gen_native_charge(clocks);
    A[7] += bytes;
}

/* BTST #0 on the bus request until the Z80 is off */
static inline void wait_for_z80(u32 pc)
{
    u32 busy;
    do {
        gen_sync(pc);
        m68k.pc = pc + 8;
        gen_native_charge(20);
        busy = gen_device_rd(Z80_BUS, 1) & 1;
        bit_tested(busy);
        RUN(pc + 8, busy ? pc : pc + 10, busy ? 10u : 8u) {}
    } while (busy);
}

/* The five register writes of a transfer to video RAM, its last through RAM as Sega asked */
static inline void transfer(u32 pc, u32 length, u32 source, u32 to, u32 start)
{
    RUN(pc, pc + 6, 12) A[5] = VDP_CONTROL;
    device(pc + 6, 20, A[5], 4, length);
    device(pc + 12, 20, A[5], 4, source);
    device(pc + 18, 12, A[5], 2, 0x977F);
    device(pc + 22, 12, A[5], 2, to);
    RUN(pc + 26, pc + 32, 16) {
        ww(AT(0xF640), start);
        tested(start, WORD);
    }
    device(pc + 32, 16, A[5], 2, rw(AT(0xF640)));
}
