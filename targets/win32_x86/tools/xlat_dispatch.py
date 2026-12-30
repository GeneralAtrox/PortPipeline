"""Recognize two-operand x87 CRT dispatch through a descriptor and XLAT.
Nearest existing: callbacks.strided proves a loop of callback records.
"""
from callbacks import ins, linear, mem


def classifier(f, entry, descriptor):
    """Prove the byte index domain from two masked lookups. Only match
    the straight-line classifier, never scan a run of code-like words."""
    edx, ebx, eax = (("r", r, 32) for r in (2, 3, 0))
    al, ah = ("r", 0, 8), ("r", 4, 8)
    head = ins(f, entry)
    if not head or head.mn != "cmp" or head.ops[0][:4] != ("m", 2, None, 1):
        return ()
    # Follow the taken control-word selection arm. No EDX clobber.
    branch = ins(f, entry+head.size)
    if not branch or branch.mn != "jne":
        return ()
    # WAIT/FNOP can stop on a pending fault. On fallthrough both preserve the index registers.
    ops = [i for i in linear(f, branch.ops[0][1], 48) if i.mn not in ("nop", "fnop")]
    if [i.mn for i in ops] != """
        mov mov fldcw mov fxam mov fnstsw mov fxch mov fxam fnstsw fxch mov
        shl sar rol mov and xlatb mov shl sar rol mov and xlatb shl shl or
        movsx and mov add add jmp""".split():
        return ()
    base = ops[3].ops
    if base[0] != ebx or base[1][0] != "i" or not f.t.span(base[1][1], 16):
        return ()
    # Check the registers that survive into the index calculation. The
    # control word and frame offsets themselves do not affect its domain.
    cl, ch = ("r", 1, 8), ("r", 5, 8)
    if (ops[0].ops[0] != ("r", 3, 16) or any(ops[k].ops[0][0] != "m" for k in (1, 5, 7))
            or ops[9].ops[0] != cl or ops[13].ops[0] != ch or ops[31].ops[0] != ("r", 1, 32)):
        return ()
    for k, reg in ((14, ch), (21, cl)):
        if (any(i.ops[0] != reg for i in ops[k:k+3]) or ops[k+3].ops != (al, reg)
                or ops[k+4].ops != (al, ("i", 15, 8))):
            return ()
    if ops[20].ops != (ah, al) or any(ops[k].ops != (ah, ("i", 1, 8)) for k in (27, 28)):
        return ()
    offset = ops[-2].ops[1]
    if (ops[29].ops != (al, ah) or ops[30].ops != (eax, al) or offset[0] != "i"
            or [i.ops for i in ops[-4:]] != [(ebx, edx), (ebx, eax), (ebx, offset), (mem(3),)]):
        return ()
    pos = base[1][1] - f.base
    values = set(f.buf[pos:pos+16])
    if values != {0, 4, 8, 12}:
        return ()
    offsets = sorted({(first << 2) | second for first in values for second in values})
    table = descriptor + offset[1]
    if not f.t.span(table, offsets[-1]+4):
        return ()
    targets = {f.t.u32(table+k) for k in offsets}
    if any(f.sec(t) != f.sec(entry) or t in f.parts or t in f.inner or f._embedded(t)
           or f.padding(t) for t in targets):
        return ()
    return targets


def tail_entries(f):
    """An actual caller selects the descriptor. Follow its direct jump to
    the frame prologue and first call, leaving the saved guest frame intact."""
    for a in f.ev:
        if f.ins.get(a, (0, None))[1] != "n" or f.buf[a-f.base] != 0xba:
            continue
        load = ins(f, a)
        if load.mn != "mov" or load.ops[0] != ("r", 2, 32) or load.ops[1][0] != "i":
            continue
        desc = load.ops[1][1]
        jump = f.ins.get(a+load.size)
        if not f.t.in_data(desc) or not jump or jump[1] != "j":
            continue
        block = [i for i in linear(f, jump[2], 12) if i.mn not in ("nop", "fnop")]
        if [i.mn for i in block] != ["push", "mov", "add", "push", "fnstcw", "cmp", "je"]:
            continue
        if block[1].ops[0] != ("r", 5, 32) or block[2].ops[0] != ("r", 4, 32):
            continue
        call = f.ins.get(block[-1].addr + block[-1].size)
        if call and call[1] == "c":
            yield from classifier(f, call[2], desc)
