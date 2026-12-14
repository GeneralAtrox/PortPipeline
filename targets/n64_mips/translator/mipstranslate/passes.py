"""Local rewrites within a single-entry straight-line block."""
from .ir import Expr, literal


def extend(value):
    return value if value.extended else Expr(f"sx({value})", True)


def fold(previous, ins):
    if not previous or previous.name != "lui" or not previous.t or previous.t != ins.s:
        return None
    hi = previous.imm << 16
    if ins.name == "ori":
        return literal(hi | (ins.imm & 65535))
    if ins.name == "addiu":
        return literal(((hi + ins.imm + 0x80000000) & 0xffffffff) - 0x80000000)
    return None
