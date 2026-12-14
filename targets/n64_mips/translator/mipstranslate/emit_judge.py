"""Static, per-instruction lowering. No guest words or runtime instruction dispatch."""
from . import delayslot, fpu
from .ir import Expr, reg, assign, literal
from .passes import fold, extend
from .structure import blocks

SIZES = {"lb":1,"lbu":1,"sb":1,"lh":2,"lhu":2,"sh":2,"lw":4,"lwu":4,"sw":4,"ld":8,"sd":8,
         "ll":4,"lld":8,"sc":4,"scd":8,"lwc1":4,"ldc1":8,"swc1":4,"sdc1":8}


def compare(code,a,b):
    symbol = {0:">=",1:">=",2:"<",3:"<",4:"==",6:"!="}[code]
    cast = "(s64)" if code in (0,2) else ""
    return f"{cast}{a} {symbol} {cast}{b}"


def lower(i, prev=None):
    n, s, t, d, v = i.name, i.s, i.t, i.d, i.imm
    a, b = reg(s), reg(t)
    op = i.word >> 26
    if n in ("nop","sync","cache"):
        return ""
    if op==17:
        return fpu.lower(i)
    if op==16:
        if s in (0,1):
            return assign(t, f"sx(c->cp[{d}])" if s==0 else f"c->cp[{d}]")
        if s in (4,5):
            return f"tc_cp_write(c,{d},{'sx('+b+')' if s==4 else b});"
        if n=="eret":
            return ("c->pc = (u32)c->cp[(c->cp[12]&4) ? 30 : 14]; "
                    "c->cp[12] &= (c->cp[12]&4) ? ~4ull : ~2ull; c->reserved = UINT32_MAX; return;")
        return f"tc_tlb(c,{i.word&63});"
    if n in ("syscall","break"):
        return f"c->fault = {8 if n=='syscall' else 9}; return;"
    if n.startswith("t"):
        test = compare((t if op==1 else i.word) & 7,a,literal(v) if op==1 else b)
        return f"if ({test}) {{ c->fault = 13; return; }}"
    if n=="lui":
        return assign(t,literal(v<<16))
    if n in ("mflo","mfhi"):
        return assign(d,"c->"+n[2:])
    if n in ("mtlo","mthi"):
        return f"c->{n[2:]} = {a};"
    if n in ("div","divu","ddiv","ddivu"):
        return f"mips_{n}{64 if n.startswith('dd') else 32}(c,{a},{b});"
    if n in ("mult","multu","dmult","dmultu"):
        return f"mips_mult(c,{a},{b},{int(n.startswith('d'))},{int(n.endswith('u'))});"
    if op>=26:
        addr = f"(u32)({a} + {literal(v)})"
        if n not in SIZES:
            exp = f"mips_{n}(c,{addr},{b})"
            return assign(t,exp) if n.startswith("l") else exp+";"
        size = SIZES[n]
        if n in ("ll","lld"):
            return assign(t,f"reserve(c,{addr},{size})")
        if n in ("sc","scd"):
            return assign(t,f"conditional(c,{addr},{size},{b})")
        if n.startswith("s"):
            value = f"fp_get(c,{t},{size*8})" if n.endswith("c1") else b
            return f"wr(c,{addr},{size},{value});"
        exp = f"rd(c,{addr},{size})"
        if n.endswith("c1"):
            return f"fp_set(c,{t},{size*8},{exp});"
        if n in ("lb","lh","lw"):
            exp = f"(u64)(s64)(int{size*8}_t){exp}"
        return assign(t,exp)
    if n.startswith(("sll","srl","sra","dsll","dsrl","dsra")):
        wide = n.startswith("d")
        typ = ("s" if "ra" in n else "u") + ("64" if wide else "32")
        shift = f"({a}&{63 if wide else 31})" if n.endswith("v") else str(i.h+32*n.endswith("32"))
        expr = Expr(f"(u64)(({typ}){b} {'<<' if 'll' in n else '>>'} {shift})", typ=="s32")
        return assign(d, expr if wide else extend(expr))
    dst = t if op else d
    result = fold(prev,i)
    if result is not None:
        return assign(dst,result)
    if op:
        b = literal(v if op not in (12,13,14) else v&65535)
    if n.startswith("slt"):
        return assign(dst,compare(2+int(n.endswith("u")),a,b))
    if "add" in n or "sub" in n:
        wide = n.startswith("d")
        if not n.endswith("u"):
            return assign(dst,f"mips_add(c,{a},{b},{int(wide)},{int('sub' in n)})")
        expr = Expr(f"{a} {'-' if 'sub' in n else '+'} {b}")
        return assign(dst,expr if wide else extend(expr))
    symbol = {"and":"&","or":"|","xor":"^","nor":"|"}[n.removesuffix("i")]
    expr = f"{a} {symbol} {b}"
    return assign(dst,f"~({expr})" if n=="nor" else expr)


def emit(nodes, name="work", call=lambda target: f"tc_call(c,{target});"):
    regions = dict(blocks(nodes))
    timed = any(i.word>>26==16 for i in nodes.values())
    visited, needed = set(), set()
    def edge(pc):
        if pc in regions:
            if pc not in visited:
                needed.add(pc)
            return f"goto L{pc:x};"
        return f"c->pc = 0x{pc & 0xffffffff:x}u; return;"

    lines = ['#include "tc_rt.h"',f"void {name}(Cpu *c) {{", "    "+edge(min(nodes))]
    # Traverse only generated edges. A delay slot may also be a normal destination.
    while needed:
        pc = min(needed)
        needed.remove(pc)
        visited.add(pc)
        block = regions[pc]
        lines.append(f"L{pc:x}: {{")
        lines.append(f"    if (c->fault || c->budget < {len(block)}u) {{ c->fault = 1; return; }}")
        lines.append(f"    c->budget -= {len(block)}u;")
        prev = None
        for i in block:
            if i.control:
                slot = lower(nodes[i.pc+4])
                body = delayslot.transfer(i,slot,edge,call,timed)
            else:
                body = [lower(i,prev)]
                if timed and i.name not in ("eret","syscall","break"):
                    body.append("tc_tick(c);")
            lines.extend("    "+line for line in body if line)
            prev = i
        if not i.control and i.name not in ("syscall","break","eret"):
            lines.append("    "+edge(i.pc+4))
        lines.append("}")
    return "\n".join(lines + ["}", ""])
