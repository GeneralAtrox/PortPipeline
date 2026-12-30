"""The console's 32-bit float arithmetic on exact integers: no infinities, no NaN, no denormals, truncation.

A value is (negative, magnitude, exponent): magnitude * 2**exponent, with an integer magnitude. Results past the
largest number become the largest number; results below the smallest normal become a zero with the sign kept.
Both the main processor's COP1 and VU0 use these rules.
"""
from math import isqrt

BIG = 0x7fffffff
OVER, UNDER = 8, 4


def split(bits):
    exponent = bits >> 23 & 255
    return bits >> 31 & 1, (bits & 0x7fffff | 0x800000) if exponent else 0, exponent - 150


def pack(neg, magnitude, exponent):
    """(bits, flags) of magnitude * 2**exponent, truncated."""
    sign = neg << 31
    if not magnitude:
        return sign, 0
    drop = magnitude.bit_length() - 24
    mantissa = magnitude >> drop if drop >= 0 else magnitude << -drop
    biased = exponent + drop + 150
    if biased > 255:
        return sign | BIG, OVER
    if biased < 1:
        return sign, UNDER
    return sign | biased << 23 | mantissa & 0x7fffff, 0


def add(a, b):
    """The adder keeps one guard bit of the smaller operand; lower bits are lost before the sum."""
    (na, ma, ea), (nb, mb, eb) = split(a), split(b)
    if not ma or not mb:
        if not ma and not mb:
            return (na & nb) << 31, 0
        return (a, 0) if ma else (b, 0)
    gap = ea - eb
    if gap < 0:
        na, ma, ea, nb, mb, eb, gap = nb, mb, eb, na, ma, ea, -gap
    if gap >= 25:
        mb = 0
    elif gap > 1:
        mb -= mb % (1 << gap - 1)
    total = (-ma if na else ma) * 2**(ea - eb if gap < 25 else 0) + (-mb if nb else mb)
    return pack(int(total < 0), abs(total), eb if gap < 25 else ea)


def sub(a, b):
    return add(a, b ^ 0x80000000)


def mul(a, b):
    (na, ma, ea), (nb, mb, eb) = split(a), split(b)
    return pack(na ^ nb, ma * mb, ea + eb)


def div(a, b):
    """Only the quotient: the caller handles a zero divisor."""
    (na, ma, ea), (nb, mb, eb) = split(a), split(b)
    return pack(na ^ nb, (ma << 60) // mb, ea - eb - 60)


def sqrt(a):
    """The root of the magnitude."""
    _, m, e = split(a)
    if e & 1:
        m, e = m << 1, e - 1
    return pack(0, isqrt(m << 60), e // 2 - 30)[0]


def order(bits):
    """A key that sorts as the hardware compares; every zero and denormal is the same."""
    if not bits & 0x7f800000:
        return 0
    return -(bits & BIG) if bits >> 31 else bits


def raw_order(bits):
    """Maximum and minimum compare the bits as sign and magnitude, denormals included."""
    return -(bits & BIG) - 1 if bits >> 31 else bits


def to_int(bits, fraction=0):
    neg, m, e = split(bits)
    e += fraction
    value = m << e if e >= 0 else m >> -e
    if value > 0x7fffffff:
        return 0x80000000 if neg else 0x7fffffff
    return (-value if neg else value) & 0xffffffff


def from_int(word, fraction=0):
    neg = word >> 31
    return pack(neg, 0x100000000 - word if neg else word, -fraction)[0]
