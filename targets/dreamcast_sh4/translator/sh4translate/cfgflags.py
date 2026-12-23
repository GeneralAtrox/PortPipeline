"""Flag hops in cfgstruct's tree: which flag values a statement list tests but never sets.

Nearest existing: cfgstruct.py - it is over its size cap, so the helper lives beside it."""
from __future__ import annotations

import re


def foreign_flags(seq, walk):
    """The flag values seq tests (`if (fl_ == K)`) but never sets: a flag hop from outside lands there. Moving such
    code into one exit's branch strands the others (Giga Wing 8c0a51cc: the tail-call epilogue went under flag 57's
    test, so flag 56's paths skipped it and returned). walk: cfgstruct.walk."""
    tests, sets = set(), set()

    def fn(_seq, _i, s, _stack):
        if s.k == "if" and isinstance(s.c, str) and (m := re.fullmatch(r"fl_ == (\d+)u", s.c)):
            tests.add(m[1])
        if s.k == "ops":
            sets.update(re.findall(r"\bfl_ = (\d+)u;", " ".join(s.a)))
    walk(seq, [], fn)
    return tests - sets
