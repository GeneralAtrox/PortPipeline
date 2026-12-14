/* gba_interp.h: the ARM7TDMI (ARMv4T, ARM and Thumb) interpreter the port falls back on when the dispatcher meets
   an address the translator never found (an undiscovered indirect call target). It steps one instruction on the
   translated code's own gba_cpu_t through the same bus (gba_r8..gba_w32) and BIOS (gba_swi), so control goes back
   to compiled C as soon as r15 reaches a translated function or a pending return address.

   The decoders and semantics follow translator/gba_ref_interp.py with arm_decode.py and thumb_decode.py, the
   answer key for the translated C. One addition: a lone Thumb BL half runs as the ARM7TDMI runs it (the oracle
   treats it as undefined). Not modelled, as in the oracle: banked registers, exceptions, cycle counts. */
#ifndef GBA_INTERP_H
#define GBA_INTERP_H
#include "gba.h"
#include "../../translator/rt/gba_cpu.h"

enum {
    GBA_K_UNDEF, GBA_K_DP, GBA_K_MUL, GBA_K_MULL, GBA_K_MEM, GBA_K_BLOCK, GBA_K_SWP,
    GBA_K_B, GBA_K_BX, GBA_K_SWI, GBA_K_MRS, GBA_K_MSR, GBA_K_BLHI, GBA_K_BLLO
};
enum { GBA_OP_IMM, GBA_OP_REG, GBA_OP_RS };
enum { GBA_PC_ARM, GBA_PC_THUMB, GBA_PC_BX };
enum {
    GBA_AND, GBA_EOR, GBA_SUB, GBA_RSB, GBA_ADD, GBA_ADC, GBA_SBC, GBA_RSC,
    GBA_TST, GBA_TEQ, GBA_CMP, GBA_CMN, GBA_ORR, GBA_MOV, GBA_BIC, GBA_MVN
};

/* Operand 2 or a memory offset. IMM: v is the value, carry -1 keeps C. REG: rm, type, n an immediate
   shift already normalised (LSR/ASR #32, RRX). RS: rm, type, n the register holding the shift amount. */
typedef struct gba_op2 {
    uint8_t form, rm, type, n;
    int carry;
    uint32_t v;
} gba_op2_t;

typedef struct gba_insn {
    uint32_t addr, size, thumb, kind, cond;
    uint32_t pc;          /* what a read of r15 gives */
    uint32_t op, s, rd, rn, rm, rs;
    gba_op2_t op2;
    uint32_t load, width, sign, pre, up, wb, rlist, user, link, acc;
    uint32_t target, tthumb, imm, spsr, pcmode;
    uint32_t store_pc;    /* what a store of r15 writes */
} gba_insn_t;

void gba_decode_arm(gba_insn_t *i, uint32_t w, uint32_t addr);
void gba_decode_thumb(gba_insn_t *i, uint32_t h, uint32_t addr, int has_next, uint32_t next);

/* Fetches (without bus side effects), decodes and executes the instruction at cpu->pc in state cpu->t.
   Returns 1 when it ran (or its condition failed), 0 when the instruction is undefined or cannot be fetched;
   then the CPU is left unchanged. */
int gba_interp_step(gba_cpu_t *cpu, const Gba *machine);
/* Executes an already decoded instruction; the same return contract. */
int gba_interp_exec(gba_cpu_t *cpu, const gba_insn_t *i);
#endif
