/* ARM-state decoder of the fallback interpreter: one 32-bit ARMv4T word into a gba_insn_t, mirroring
   translator/arm_decode.py field for field (data processing, MUL/MLA, long multiplies, LDR/STR(B),
   halfword and signed loads, LDM/STM, SWP(B), B/BL, BX, SWI, MRS/MSR). Anything else is GBA_K_UNDEF. */
#include "gba_interp.h"

#include <string.h>

static uint32_t bit(uint32_t w, unsigned n)
{
    return (w >> n) & 1u;
}

static uint32_t arm_sext(uint32_t v, unsigned bits)
{
    uint32_t m = 1u << (bits - 1u);
    v &= (m << 1) - 1u;
    return (v ^ m) - m;
}

static void shifted(gba_op2_t *o, uint32_t w)
{
    uint32_t rm = w & 15u, t = (w >> 5) & 3u, n;
    o->rm = (uint8_t)rm;
    o->carry = -1;
    if (w & 0x10u) {
        o->form = GBA_OP_RS;
        o->type = (uint8_t)t;
        o->n = (uint8_t)((w >> 8) & 15u);
        return;
    }
    n = (w >> 7) & 31u;
    if (n == 0u) {
        if (t == GBA_LSR || t == GBA_ASR) {
            n = 32u;
        } else if (t == GBA_ROR) {
            t = GBA_RRX;
            n = 1u;
        }
    }
    o->form = GBA_OP_REG;
    o->type = (uint8_t)t;
    o->n = (uint8_t)n;
}

static void imm(gba_op2_t *o, uint32_t v, int carry)
{
    o->form = GBA_OP_IMM;
    o->v = v;
    o->carry = carry;
}

static void rot_imm(gba_op2_t *o, uint32_t w)
{
    uint32_t rot = (w >> 8) & 15u, v = gba_ror(w & 0xFFu, rot * 2u);
    imm(o, v, rot ? (int)(v >> 31) : -1);
}

static void reg_lsl0(gba_op2_t *o, uint32_t rm)
{
    o->form = GBA_OP_REG;
    o->rm = (uint8_t)rm;
    o->type = GBA_LSL;
    o->n = 0;
    o->carry = -1;
}

static void halfword(gba_insn_t *i, uint32_t w)
{
    uint32_t sh = (w >> 5) & 3u, load = bit(w, 20);
    if (!load && sh != 1u)
        return; /* LDRD/STRD are ARMv5E */
    i->kind = GBA_K_MEM;
    i->load = load;
    i->width = (sh == 1u || sh == 3u) ? 2u : 1u;
    i->sign = sh >= 2u;
    i->pre = bit(w, 24);
    i->up = bit(w, 23);
    i->wb = bit(w, 21) || !i->pre;
    i->rn = (w >> 16) & 15u;
    i->rd = (w >> 12) & 15u;
    if (bit(w, 22))
        imm(&i->op2, ((w >> 4) & 0xF0u) | (w & 15u), -1);
    else
        reg_lsl0(&i->op2, w & 15u);
}

static void data(gba_insn_t *i, uint32_t w)
{
    uint32_t op = (w >> 21) & 15u, s = bit(w, 20);
    if (op >= GBA_TST && op <= GBA_CMN && !s) {
        if ((w & 0x0FBF0FFFu) == 0x010F0000u) {
            i->kind = GBA_K_MRS;
            i->spsr = bit(w, 22);
            i->rd = (w >> 12) & 15u;
        } else if ((w & 0x0DB0F000u) == 0x0120F000u) {
            i->kind = GBA_K_MSR;
            i->spsr = bit(w, 22);
            i->imm = (w >> 16) & 15u;
            if (bit(w, 25))
                rot_imm(&i->op2, w);
            else
                reg_lsl0(&i->op2, w & 15u);
        }
        return;
    }
    i->kind = GBA_K_DP;
    i->op = op;
    i->s = s;
    i->rn = (w >> 16) & 15u;
    i->rd = (w >> 12) & 15u;
    if (bit(w, 25))
        rot_imm(&i->op2, w);
    else
        shifted(&i->op2, w);
    if (i->op2.form == GBA_OP_RS)
        i->pc = i->addr + 12u; /* a register-specified shift reads r15 one fetch later */
    if (i->rd == 15u && s && !(op >= GBA_TST && op <= GBA_CMN))
        i->kind = GBA_K_UNDEF; /* movs pc, lr: exception return */
}

void gba_decode_arm(gba_insn_t *i, uint32_t w, uint32_t addr)
{
    uint32_t top;
    memset(i, 0, sizeof *i);
    i->addr = addr;
    i->size = 4u;
    i->cond = w >> 28;
    i->pc = addr + 8u;
    i->pcmode = GBA_PC_ARM;
    i->store_pc = addr + 12u;
    i->width = 4u;
    i->pre = i->up = 1u;
    if (i->cond == 15u)
        return;
    if ((w & 0x0FFFFFF0u) == 0x012FFF10u) {
        i->kind = GBA_K_BX;
        i->rm = w & 15u;
        i->pcmode = GBA_PC_BX;
        return;
    }
    if ((w & 0x0FC000F0u) == 0x00000090u) {
        i->kind = GBA_K_MUL;
        i->acc = bit(w, 21);
        i->s = bit(w, 20);
        i->rd = (w >> 16) & 15u;
        i->rn = (w >> 12) & 15u;
        i->rs = (w >> 8) & 15u;
        i->rm = w & 15u;
        return;
    }
    if ((w & 0x0F8000F0u) == 0x00800090u) {
        i->kind = GBA_K_MULL;
        i->sign = bit(w, 22);
        i->acc = bit(w, 21);
        i->s = bit(w, 20);
        i->rn = (w >> 16) & 15u; /* RdHi */
        i->rd = (w >> 12) & 15u; /* RdLo */
        i->rs = (w >> 8) & 15u;
        i->rm = w & 15u;
        return;
    }
    if ((w & 0x0FB00FF0u) == 0x01000090u) {
        i->kind = GBA_K_SWP;
        i->width = bit(w, 22) ? 1u : 4u;
        i->load = 1u;
        i->rn = (w >> 16) & 15u;
        i->rd = (w >> 12) & 15u;
        i->rm = w & 15u;
        return;
    }
    if ((w & 0x0E000090u) == 0x00000090u && (w & 0x60u)) {
        halfword(i, w);
        return;
    }
    if (((w >> 26) & 3u) == 0u) {
        data(i, w);
        return;
    }
    if (((w >> 26) & 3u) == 1u) {
        if (bit(w, 25) && bit(w, 4))
            return;
        i->kind = GBA_K_MEM;
        i->load = bit(w, 20);
        i->width = bit(w, 22) ? 1u : 4u;
        i->pre = bit(w, 24);
        i->up = bit(w, 23);
        i->wb = bit(w, 21) || !i->pre;
        i->rn = (w >> 16) & 15u;
        i->rd = (w >> 12) & 15u;
        if (bit(w, 25))
            shifted(&i->op2, w);
        else
            imm(&i->op2, w & 0xFFFu, -1);
        return;
    }
    top = (w >> 25) & 7u;
    if (top == 4u) {
        i->kind = (w & 0xFFFFu) ? GBA_K_BLOCK : GBA_K_UNDEF;
        i->pre = bit(w, 24);
        i->up = bit(w, 23);
        i->user = bit(w, 22);
        i->wb = bit(w, 21);
        i->load = bit(w, 20);
        i->rn = (w >> 16) & 15u;
        i->rlist = w & 0xFFFFu;
        return;
    }
    if (top == 5u) {
        i->kind = GBA_K_B;
        i->link = bit(w, 24);
        i->target = addr + 8u + (arm_sext(w, 24) << 2);
        return;
    }
    if (((w >> 24) & 15u) == 15u) {
        i->kind = GBA_K_SWI;
        i->imm = (w >> 16) & 0xFFu; /* the GBA BIOS reads the comment's top byte in ARM state */
    }
}
