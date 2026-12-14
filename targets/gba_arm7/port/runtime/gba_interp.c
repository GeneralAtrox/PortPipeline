/* Executor of the fallback interpreter: the semantics of translator/gba_ref_interp.py on the translated code's
   gba_cpu_t, through the port's bus (gba_r8..gba_w32) and BIOS (gba_swi). Every operation is written out here
   rather than borrowed from the emitter, so the two stay independent; gba_cpu.h supplies only the barrel shifter
   and the rotated-load helpers that define the ARM7TDMI's memory quirks. */
#include "gba_interp.h"

static int cond_ok(const gba_cpu_t *s, uint32_t c)
{
    switch (c) {
    case 0: return s->z;
    case 1: return !s->z;
    case 2: return s->c;
    case 3: return !s->c;
    case 4: return s->n;
    case 5: return !s->n;
    case 6: return s->v;
    case 7: return !s->v;
    case 8: return s->c && !s->z;
    case 9: return !s->c || s->z;
    case 10: return s->n == s->v;
    case 11: return s->n != s->v;
    case 12: return !s->z && s->n == s->v;
    case 13: return s->z || s->n != s->v;
    case 14: return 1;
    default: return 0;
    }
}

static uint32_t reg(const gba_cpu_t *s, const gba_insn_t *i, uint32_t r)
{
    return r == 15u ? i->pc : s->r[r];
}

static uint32_t operand(const gba_cpu_t *s, const gba_insn_t *i, uint32_t *carry)
{
    const gba_op2_t *o = &i->op2;
    *carry = s->c;
    if (o->form == GBA_OP_IMM) {
        if (o->carry >= 0)
            *carry = (uint32_t)o->carry;
        return o->v;
    }
    if (o->form == GBA_OP_RS)
        return gba_shift(reg(s, i, o->rm), o->type, s->r[o->n] & 0xFFu, carry);
    return gba_shift(reg(s, i, o->rm), o->type, o->n, carry);
}

static void jump(gba_cpu_t *s, uint32_t v, uint32_t mode)
{
    gba_jump(s, v, mode == GBA_PC_BX ? v & 1u : mode == GBA_PC_THUMB);
}

static void setr(gba_cpu_t *s, const gba_insn_t *i, uint32_t r, uint32_t v)
{
    if (r == 15u)
        jump(s, v, i->pcmode);
    else
        s->r[r] = v;
}

static void nz(gba_cpu_t *s, uint32_t v)
{
    s->n = v >> 31;
    s->z = v == 0u;
}

static void x_dp(gba_cpu_t *s, const gba_insn_t *i)
{
    uint32_t sc, b = operand(s, i, &sc), a = reg(s, i, i->rn), op = i->op, r;
    uint32_t c = s->c, x = a, y = b, cin = 1u;
    int logical = 1;
    switch (op) {
    case GBA_AND: case GBA_TST: r = a & b; break;
    case GBA_EOR: case GBA_TEQ: r = a ^ b; break;
    case GBA_ORR: r = a | b; break;
    case GBA_MOV: r = b; break;
    case GBA_BIC: r = a & ~b; break;
    case GBA_MVN: r = ~b; break;
    default:
        logical = 0;
        if (op == GBA_RSB || op == GBA_RSC) {
            x = b;
            y = a;
        }
        if (op == GBA_SBC || op == GBA_RSC)
            cin = c;
        if (op == GBA_ADD || op == GBA_CMN || op == GBA_ADC) {
            uint64_t total = (uint64_t)x + y + (op == GBA_ADC ? c : 0u);
            r = (uint32_t)total;
            if (i->s) {
                s->c = (uint32_t)(total >> 32);
                s->v = (~(x ^ y) & (x ^ r)) >> 31;
            }
        } else {
            uint64_t take = (uint64_t)y + (1u - cin);
            r = x - y - (1u - cin);
            if (i->s) {
                s->c = (uint64_t)x >= take;
                s->v = ((x ^ y) & (x ^ r)) >> 31;
            }
        }
        break;
    }
    if (i->s) {
        nz(s, r);
        if (logical)
            s->c = sc;
    }
    if (op < GBA_TST || op > GBA_CMN)
        setr(s, i, i->rd, r);
}

static void x_mul(gba_cpu_t *s, const gba_insn_t *i)
{
    uint32_t r = s->r[i->rm] * s->r[i->rs] + (i->acc ? s->r[i->rn] : 0u);
    if (i->s)
        nz(s, r);
    setr(s, i, i->rd, r);
}

static void x_mull(gba_cpu_t *s, const gba_insn_t *i)
{
    uint32_t a = s->r[i->rm], b = s->r[i->rs];
    uint64_t p = i->sign ? (uint64_t)((int64_t)(int32_t)a * (int32_t)b) : (uint64_t)a * b;
    if (i->acc)
        p += (uint64_t)s->r[i->rn] << 32 | s->r[i->rd];
    s->r[i->rd] = (uint32_t)p;
    s->r[i->rn] = (uint32_t)(p >> 32);
    if (i->s) {
        s->n = (uint32_t)(p >> 63);
        s->z = p == 0u;
    }
}

static uint32_t load(gba_cpu_t *s, uint32_t a, uint32_t width, uint32_t sign)
{
    if (width == 4u)
        return gba_ld32(s, a);
    if (width == 2u)
        return sign ? gba_ld16s(s, a) : gba_ld16(s, a);
    return sign ? gba_ld8s(s, a) : gba_r8(s, a);
}

static void store(gba_cpu_t *s, uint32_t a, uint32_t width, uint32_t v)
{
    if (width == 4u)
        gba_w32(s, a & ~3u, v);
    else if (width == 2u)
        gba_w16(s, a & ~1u, v);
    else
        gba_w8(s, a, v);
}

static void x_mem(gba_cpu_t *s, const gba_insn_t *i)
{
    uint32_t unused, base = reg(s, i, i->rn), off = operand(s, i, &unused);
    uint32_t moved = i->up ? base + off : base - off, ea = i->pre ? moved : base;
    uint32_t val = i->rd == 15u ? i->store_pc : s->r[i->rd];
    if (i->wb)
        s->r[i->rn] = moved;
    if (i->load)
        setr(s, i, i->rd, load(s, ea, i->width, i->sign));
    else
        store(s, ea, i->width, val);
}

static void x_block(gba_cpu_t *s, const gba_insn_t *i)
{
    uint32_t regs[16], vals[16], n = 0u, k, base = s->r[i->rn], start, now;
    for (k = 0u; k < 16u; k++)
        if (i->rlist >> k & 1u)
            regs[n++] = k;
    start = i->up ? base + (i->pre ? 4u : 0u) : base - 4u * n + (i->pre ? 0u : 4u);
    now = i->up ? base + 4u * n : base - 4u * n;
    if (!i->load) {
        for (k = 0u; k < n; k++) {
            uint32_t r = regs[k];
            uint32_t v = r == 15u ? i->store_pc : (r == i->rn && i->wb && k ? now : s->r[r]);
            gba_w32(s, (start + 4u * k) & ~3u, v);
        }
        if (i->wb)
            s->r[i->rn] = now;
        return;
    }
    for (k = 0u; k < n; k++)
        vals[k] = gba_r32(s, (start + 4u * k) & ~3u);
    if (i->wb)
        s->r[i->rn] = now;
    for (k = 0u; k < n; k++)
        setr(s, i, regs[k], vals[k]);
}

static void x_swp(gba_cpu_t *s, const gba_insn_t *i)
{
    uint32_t a = s->r[i->rn], old = load(s, a, i->width, 0u);
    store(s, a, i->width, s->r[i->rm]);
    setr(s, i, i->rd, old);
}

static void x_msr(gba_cpu_t *s, const gba_insn_t *i)
{
    uint32_t unused, v = operand(s, i, &unused);
    gba_msr(s, v, i->imm, (int)i->spsr);
}

int gba_interp_exec(gba_cpu_t *s, const gba_insn_t *i)
{
    if (i->kind == GBA_K_UNDEF || (i->kind == GBA_K_BLOCK && i->user && i->load && (i->rlist >> 15 & 1u)))
        return 0;
    /* Fall through first: any write to r15 below replaces it, and reads of r15 use i->pc. */
    gba_jump(s, i->addr + i->size, i->thumb);
    if (!cond_ok(s, i->cond))
        return 1;
    switch (i->kind) {
    case GBA_K_DP: x_dp(s, i); break;
    case GBA_K_MUL: x_mul(s, i); break;
    case GBA_K_MULL: x_mull(s, i); break;
    case GBA_K_MEM: x_mem(s, i); break;
    case GBA_K_BLOCK: x_block(s, i); break;
    case GBA_K_SWP: x_swp(s, i); break;
    case GBA_K_B:
        if (i->link)
            s->r[14] = (i->addr + i->size) | i->thumb;
        gba_jump(s, i->target, i->tthumb);
        break;
    case GBA_K_BX: jump(s, reg(s, i, i->rm), GBA_PC_BX); break;
    case GBA_K_SWI: gba_swi(s, i->imm); break;
    case GBA_K_MRS: setr(s, i, i->rd, i->spsr ? s->spsr : gba_cpsr(s)); break;
    case GBA_K_MSR: x_msr(s, i); break;
    case GBA_K_BLHI: s->r[14] = i->target; break;
    default: { /* GBA_K_BLLO: the second BL half alone jumps to lr + offset */
        uint32_t target = s->r[14] + i->imm;
        s->r[14] = (i->addr + 2u) | 1u;
        gba_jump(s, target, 1u);
        break;
    }
    }
    return 1;
}

int gba_interp_step(gba_cpu_t *cpu, const Gba *machine)
{
    gba_insn_t i;
    uint32_t pc = cpu->pc;
    if (cpu->t) {
        const uint8_t *h = gba_guest_ptr(machine, pc & ~1u, 2u), *nx = gba_guest_ptr(machine, (pc & ~1u) + 2u, 2u);
        if (!h)
            return 0;
        gba_decode_thumb(&i, gba_le16(h), pc & ~1u, nx != NULL, nx ? gba_le16(nx) : 0u);
    } else {
        const uint8_t *w = gba_guest_ptr(machine, pc & ~3u, 4u);
        if (!w)
            return 0;
        gba_decode_arm(&i, gba_le32(w), pc & ~3u);
    }
    return gba_interp_exec(cpu, &i);
}
