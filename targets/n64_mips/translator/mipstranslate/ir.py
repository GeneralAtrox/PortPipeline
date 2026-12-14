"""Scalar expression widths distinguish sign-extended words from doublewords."""
from dataclasses import dataclass


@dataclass(frozen=True)
class Expr:
    code: str
    extended: bool = False

    def __str__(self):
        return self.code


def literal(x):
    return Expr(f"0x{x & 0xffffffffffffffff:x}ull", -(1<<31) <= x < 1<<31)


def reg(i):
    return f"c->r[{i}]"


def assign(i, value):
    return f"{reg(i)} = {value};" if i else f"(void)({value});"
