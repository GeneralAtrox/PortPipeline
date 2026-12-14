"""Optional GBA C transforms and the local proofs that permit them."""
from insn import ADC, AL, LOGICAL, LR, MOV, NO_WRITE, PC, RRX, RSC, SBC, LSL, is_return

PASSES = frozenset(("inline_mem", "direct_call", "dead_flags"))
NZ, C, V = 3, 4, 8
NZCV = NZ | C | V


def parse_passes(value):
    if value == "off":
        return frozenset()
    if value == "on":
        return PASSES
    passes = frozenset(value.split(","))
    if passes - PASSES:
        raise ValueError("expected off, on, or a comma-separated list of " + ", ".join(sorted(PASSES)))
    return passes


def flag_effect(i):
    """Return read, possible-write and guaranteed-write masks, or stop at a state observer."""
    if i.cond != AL:
        return None
    if i.kind in ("mul", "mull"):
        writes = NZ if i.s else 0
        return 0, writes, writes
    if i.kind != "dp" or (i.rd == PC and i.op not in NO_WRITE):
        return None
    op2 = i.op2
    reads = C if i.op in (ADC, SBC, RSC) or (op2[0] != "imm" and op2[2] == RRX) else 0
    if not i.s:
        return reads, 0, 0
    if i.op not in LOGICAL:
        return reads, NZCV, NZCV
    if op2[0] == "rs":
        # A register shift by zero preserves the previous C.
        return reads, NZ | C, NZ
    sets_c = op2[2] is not None if op2[0] == "imm" else op2[2:] != (LSL, 0)
    writes = NZ | (C if sets_c else 0)
    return reads, writes, writes


def dead_flag_sites(entry, insns, tables):
    joins = {entry}
    for i in insns:
        if i.kind == "b":
            joins.add((i.target, i.tthumb))
        joins.update((target, i.thumb) for target in tables.get(i.key, ()))
    live = NZCV
    next_addr = None
    dead = set()
    for i in reversed(insns):
        effect = flag_effect(i)
        if i.addr + i.size != next_addr:
            live = NZCV
        if effect is None:
            live = NZCV
        else:
            reads, writes, kills = effect
            if writes and not live & writes:
                dead.add(i.key)
            live = (live & ~kills) | reads
        if i.key in joins:
            live = NZCV
        next_addr = i.addr
    return dead


def returns_directly(entry, insns):
    """Prove a straight-line register-only callee returns to its incoming LR."""
    if not insns or insns[0].key != entry:
        return False
    ret = insns[-1]
    if ret.cond != AL or not is_return(ret):
        return False
    if ret.kind != "bx" and not (ret.kind == "dp" and ret.op == MOV and not ret.s
                                 and ret.op2 == ("reg", LR, LSL, 0)):
        return False
    for i, successor in zip(insns, insns[1:]):
        if i.addr + i.size != successor.addr or flag_effect(i) is None:
            return False
        if i.kind == "mull" and i.rn == LR:
            return False
        if i.rd == LR and (i.kind != "dp" or i.op not in NO_WRITE):
            return False
    return True
