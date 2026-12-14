/* Thumb-state decoder of the fallback interpreter: one 16-bit ARMv4T instruction (formats 1-19) into the
   gba_insn_t of the ARM operation it is defined as, mirroring translator/thumb_decode.py. A BL pair decodes
   as one 4-byte branch; a lone BL half decodes as GBA_K_BLHI / GBA_K_BLLO and runs as the ARM7TDMI runs it. */
#include "gba_interp.h"

#include <string.h>

enum { ALU_SH = 0x100, ALU_NEG = 0x200, ALU_MUL = 0x300 };
static const uint16_t ALU4[16] = {
    GBA_AND, GBA_EOR, ALU_SH | GBA_LSL, ALU_SH | GBA_LSR, ALU_SH | GBA_ASR, GBA_ADC, GBA_SBC, ALU_SH | GBA_ROR,
    GBA_TST, ALU_NEG, GBA_CMP, GBA_CMN, GBA_ORR, ALU_MUL, GBA_BIC, GBA_MVN,
};
static const uint8_t M3[4] = {GBA_MOV, GBA_CMP, GBA_ADD, GBA_SUB};

static uint32_t thumb_sext(uint32_t v, unsigned bits)
{
    uint32_t m = 1u << (bits - 1u);
    v &= (m << 1) - 1u;
    return (v ^ m) - m;
}

static void op_imm(gba_op2_t *o, uint32_t v)
{
    o->form = GBA_OP_IMM;
    o->v = v;
    o->carry = -1;
}

static void op_reg(gba_op2_t *o, uint32_t form, uint32_t rm, uint32_t type, uint32_t n)
{
    o->form = (uint8_t)form;
    o->rm = (uint8_t)rm;
    o->type = (uint8_t)type;
    o->n = (uint8_t)n;
    o->carry = -1;
}

static void dp(gba_insn_t *i, uint32_t op, uint32_t rd, uint32_t rn, uint32_t s)
{
    i->kind = GBA_K_DP;
    i->op = op;
    i->rd = rd;
    i->rn = rn;
    i->s = s;
}

static void mem(gba_insn_t *i, uint32_t load, uint32_t width, uint32_t sign, uint32_t rd, uint32_t rn)
{
    i->kind = GBA_K_MEM;
    i->load = load;
    i->width = width;
    i->sign = sign;
    i->rd = rd;
    i->rn = rn;
    i->pre = i->up = 1u;
    i->wb = 0u;
}

static void block(gba_insn_t *i, uint32_t load, uint32_t rn, uint32_t rlist, uint32_t pre, uint32_t up)
{
    i->kind = rlist ? GBA_K_BLOCK : GBA_K_UNDEF;
    i->load = load;
    i->rn = rn;
    i->rlist = rlist;
    i->pre = pre;
    i->up = up;
    i->wb = 1u;
}

static void alu(gba_insn_t *i, uint32_t h, uint32_t rd, uint32_t rs)
{
    uint32_t a = ALU4[(h >> 6) & 15u];
    if (a & ALU_SH) {
        dp(i, GBA_MOV, rd, 0u, 1u);
        op_reg(&i->op2, GBA_OP_RS, rd, a & 0xFFu, rs);
    } else if (a == ALU_NEG) {
        dp(i, GBA_RSB, rd, rs, 1u);
        op_imm(&i->op2, 0u);
    } else if (a == ALU_MUL) {
        i->kind = GBA_K_MUL;
        i->s = 1u;
        i->rd = rd;
        i->rm = rs;
        i->rs = rd;
    } else {
        int test = a == GBA_TST || a == GBA_CMP || a == GBA_CMN;
        dp(i, a, test ? 0u : rd, test || a == GBA_MVN ? (test ? rd : 0u) : rd, 1u);
        op_reg(&i->op2, GBA_OP_REG, rs, GBA_LSL, 0u);
    }
}

static void lower(gba_insn_t *i, uint32_t h, uint32_t rd, uint32_t rs)
{
    uint32_t top3 = h >> 13;
    if (top3 == 0u) {
        uint32_t op = (h >> 11) & 3u, n;
        if (op == 3u) { /* format 2: add/sub register or 3-bit immediate */
            uint32_t v = (h >> 6) & 7u;
            dp(i, (h & 0x200u) ? GBA_SUB : GBA_ADD, rd, rs, 1u);
            if (h & 0x400u)
                op_imm(&i->op2, v);
            else
                op_reg(&i->op2, GBA_OP_REG, v, GBA_LSL, 0u);
            return;
        }
        n = (h >> 6) & 31u; /* format 1: move shifted register */
        if (n == 0u && (op == GBA_LSR || op == GBA_ASR))
            n = 32u;
        dp(i, GBA_MOV, rd, 0u, 1u);
        op_reg(&i->op2, GBA_OP_REG, rs, op, n);
        return;
    }
    if (top3 == 1u) { /* format 3: mov/cmp/add/sub immediate */
        uint32_t r = (h >> 8) & 7u;
        dp(i, M3[(h >> 11) & 3u], r, r, 1u);
        op_imm(&i->op2, h & 0xFFu);
        return;
    }
    if (h >> 10 == 0x10u) {
        alu(i, h, rd, rs);
        return;
    }
    if (h >> 10 == 0x11u) { /* format 5: hi-register ops and BX */
        uint32_t op = (h >> 8) & 3u, hs = rs | ((h >> 3) & 8u), hd = rd | ((h >> 4) & 8u);
        if (op == 3u) {
            i->kind = GBA_K_BX;
            i->rm = hs;
            i->pcmode = GBA_PC_BX;
            return;
        }
        if (op == 1u)
            dp(i, GBA_CMP, 0u, hd, 1u);
        else
            dp(i, op == 0u ? GBA_ADD : GBA_MOV, hd, hd, 0u);
        op_reg(&i->op2, GBA_OP_REG, hs, GBA_LSL, 0u);
        return;
    }
    if (h >> 11 == 9u) { /* format 6: PC-relative load */
        i->pc = (i->addr + 4u) & ~3u;
        mem(i, 1u, 4u, 0u, (h >> 8) & 7u, 15u);
        op_imm(&i->op2, (h & 0xFFu) * 4u);
        return;
    }
    if (h >> 12 == 5u) {
        static const uint8_t f8[4][3] = {{0, 2, 0}, {1, 1, 1}, {1, 2, 0}, {1, 2, 1}};
        if (!(h & 0x200u)) { /* format 7: register offset word/byte */
            mem(i, (h >> 11) & 1u, (h & 0x400u) ? 1u : 4u, 0u, rd, rs);
        } else { /* format 8: sign-extended byte/halfword */
            const uint8_t *f = f8[(h >> 10) & 3u];
            mem(i, f[0], f[1], f[2], rd, rs);
        }
        op_reg(&i->op2, GBA_OP_REG, (h >> 6) & 7u, GBA_LSL, 0u);
    }
}

static void upper(gba_insn_t *i, uint32_t h, uint32_t rd, uint32_t rs, int has_next, uint32_t next)
{
    uint32_t addr = i->addr;
    if (h >> 13 == 3u) { /* format 9: immediate offset word/byte */
        uint32_t byte = (h >> 12) & 1u, n = (h >> 6) & 31u;
        mem(i, (h >> 11) & 1u, byte ? 1u : 4u, 0u, rd, rs);
        op_imm(&i->op2, byte ? n : n * 4u);
    } else if (h >> 12 == 8u) { /* format 10: halfword immediate offset */
        mem(i, (h >> 11) & 1u, 2u, 0u, rd, rs);
        op_imm(&i->op2, ((h >> 6) & 31u) * 2u);
    } else if (h >> 12 == 9u) { /* format 11: SP-relative */
        mem(i, (h >> 11) & 1u, 4u, 0u, (h >> 8) & 7u, 13u);
        op_imm(&i->op2, (h & 0xFFu) * 4u);
    } else if (h >> 12 == 10u) { /* format 12: load address */
        if (!(h & 0x800u))
            i->pc = (addr + 4u) & ~3u;
        dp(i, GBA_ADD, (h >> 8) & 7u, (h & 0x800u) ? 13u : 15u, 0u);
        op_imm(&i->op2, (h & 0xFFu) * 4u);
    } else if (h >> 8 == 0xB0u) { /* format 13: add offset to SP */
        dp(i, (h & 0x80u) ? GBA_SUB : GBA_ADD, 13u, 13u, 0u);
        op_imm(&i->op2, (h & 0x7Fu) * 4u);
    } else if (h >> 12 == 11u && ((h >> 9) & 3u) == 2u) { /* format 14: push/pop */
        uint32_t rl = h & 0xFFu;
        if (h & 0x800u)
            block(i, 1u, 13u, rl | ((h & 0x100u) ? 0x8000u : 0u), 0u, 1u);
        else
            block(i, 0u, 13u, rl | ((h & 0x100u) ? 0x4000u : 0u), 1u, 0u);
    } else if (h >> 12 == 12u) { /* format 15: multiple load/store */
        block(i, (h >> 11) & 1u, (h >> 8) & 7u, h & 0xFFu, 0u, 1u);
    } else if (h >> 12 == 13u) {
        uint32_t c = (h >> 8) & 15u;
        if (c == 15u) { /* format 17: software interrupt */
            i->kind = GBA_K_SWI;
            i->imm = h & 0xFFu;
        } else if (c != 14u) { /* format 16: conditional branch */
            i->kind = GBA_K_B;
            i->cond = c;
            i->tthumb = 1u;
            i->target = addr + 4u + thumb_sext(h, 8) * 2u;
        }
    } else if (h >> 11 == 0x1Cu) { /* format 18: unconditional branch */
        i->kind = GBA_K_B;
        i->tthumb = 1u;
        i->target = addr + 4u + thumb_sext(h, 11) * 2u;
    } else if (h >> 11 == 0x1Eu) { /* format 19: long branch with link */
        if (has_next && (next >> 11) == 0x1Fu) {
            i->kind = GBA_K_B;
            i->size = 4u;
            i->link = i->tthumb = 1u;
            i->target = addr + 4u + (thumb_sext(h, 11) << 12) + ((next & 0x7FFu) << 1);
        } else {
            i->kind = GBA_K_BLHI;
            i->target = addr + 4u + (thumb_sext(h, 11) << 12);
        }
    } else if (h >> 11 == 0x1Fu) {
        i->kind = GBA_K_BLLO;
        i->imm = (h & 0x7FFu) << 1;
    }
}

void gba_decode_thumb(gba_insn_t *i, uint32_t h, uint32_t addr, int has_next, uint32_t next)
{
    memset(i, 0, sizeof *i);
    h &= 0xFFFFu;
    i->addr = addr;
    i->size = 2u;
    i->thumb = 1u;
    i->cond = 14u;
    i->pc = addr + 4u;
    i->pcmode = GBA_PC_THUMB;
    i->store_pc = addr + 4u;
    i->width = 4u;
    i->pre = i->up = 1u;
    if (h >> 13 <= 2u || h >> 12 == 5u)
        lower(i, h, h & 7u, (h >> 3) & 7u);
    else
        upper(i, h, h & 7u, (h >> 3) & 7u, has_next, next & 0xFFFFu);
}
