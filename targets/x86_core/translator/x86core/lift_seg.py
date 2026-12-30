"""Guest selector operations, independent of the host segment state."""
from .lift import NONE, ZF, ea, rd, wr


def lift(i):
    op, *rest = i.ops
    if i.mn == "verr":
        return "zf = xb_readable(%s);" % rd(op), (0, ZF, 0, 0)
    if i.mn == "getseg":
        return wr(op, "xb_selector(c, %du)" % rest[0][1]), NONE
    if i.mn == "setseg":
        return "xb_set_selector(c, %du, %s);" % (op[1], rd(rest[0])), NONE
    if i.mn == "les":
        return ("{ u32 p = %s, v = rd32(p); xb_set_selector(c, 0u, rd16(p + 4u)); %s }"
                % (ea(rest[0]), wr(op, "v"))), NONE
    n = op[2] // 8
    if i.mn == "pushseg":
        return "wr16(esp - %du, xb_selector(c, %du)); esp -= %du;" % (n, op[1], n), NONE
    return "xb_set_selector(c, %du, rd16(esp)); esp += %du;" % (op[1], n), NONE


HANDLERS = dict.fromkeys(("pushseg", "popseg", "getseg", "setseg", "les", "verr"), lift)


def guard(i, text):
    if not i.access:
        return text
    repeat = "ecx && " if i.rep and i.mn in ("movs", "cmps", "lods", "stos", "scas") else ""
    if repeat and i.addr16:
        repeat = "(ecx & 65535u) && "
    return ('if (%s(c->seg_null & %du)) { XB_SAVE(c); xb_segment_fault(c); return; } '
            % (repeat, i.access)) + text
