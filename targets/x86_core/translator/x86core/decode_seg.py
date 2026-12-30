"""Selector operations in protected mode with a 32-bit stack."""
STACK = {0x06: 0, 0x07: 0, 0x0e: 1, 0x16: 2, 0x17: 2, 0x1e: 3, 0x1f: 3}
EXT = {0xa0: 4, 0xa1: 4, 0xa8: 5, 0xa9: 5}


def meaning(ins, two, op, reg, rm, bits):
    stack = EXT if two else STACK
    if op in stack:
        ins.mn = "popseg" if op & 1 else "pushseg"
        ins.ops = (("seg", stack[op], bits),)
    elif two and op == 0 and reg == 4:
        ins.mn, ins.ops = "verr", (rm + (16,),)
    elif not two and op == 0x8c and reg < 6:
        ins.mn = "getseg"
        ins.ops = (rm + (bits if rm[0] == "r" else 16,), ("seg", reg, 16))
    elif not two and op == 0x8e and reg < 6 and reg != 1:
        ins.mn, ins.ops = "setseg", (("seg", reg, 16), rm + (16,))
    elif not two and op == 0xc4 and rm[0] == "m" and bits == 32:
        ins.mn, ins.ops = "les", (("r", reg, 32), rm + (48,))


def accesses(ins, override):
    """Bit mask of selectors used for addressing, excluding LEA."""
    names = ("es", "cs", "ss", "ds", "fs", "gs")
    if ins.mn in ("movs", "cmps", "lods", "stos", "scas"):
        dst = int(ins.mn != "lods")
        return dst if ins.mn in ("stos", "scas") else dst | 1 << names.index(override or "ds")
    if ins.mn != "lea":
        for arg in ins.ops:
            if isinstance(arg, tuple) and arg[0] == "m":
                return 1 << names.index(override or ("ss" if arg[1] in (4, 5) else "ds"))
    return 0
