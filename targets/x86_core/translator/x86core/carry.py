"""Proof for bit selectors formed by ADC r,r after sign extraction.
A direct call is opaque unless a bounded callee walk proves preservation.
A dynamic guard also protects the switch from changed indirect slots.
"""
import struct

from .decode import decode, Undecodable
from .jtable import _effect, _succ, _prev
from .decode_x87 import MNEMONICS

# Restrict the interprocedural check to instructions with known GPR effects.
PLAIN = {"mov", "xor", "and", "or", "add", "sub", "cmp", "test", "shl", "shr",
         "nop", "push", "pop", "inc", "dec", "ret", "call"} | set(MNEMONICS)


def _preserves(ws, call, value, reg):
    """Follow a direct helper including a statically selected case. No
    unknown exits, register writes, recursion or unbounded table scan."""
    if call.ops[0][0] != "j" or reg == 4:
        return False
    work, seen, returned = [(call.ops[0][1], value)], set(), False
    while work:
        a, arg = work.pop()
        if (a, arg) in seen:
            continue
        section = ws.section(a)
        if not section or not section.get("code") or len(seen) >= 256:
            return False
        seen.add((a, arg))
        try:
            i = decode(ws.buf, a - ws.base, a)
        except (Undecodable, IndexError, struct.error):
            return False
        if not i.mn or i.stop or (i.mn not in PLAIN and not i.mn.startswith("j")):
            return False
        if i.mn == "call":
            if i.ops[0][0] != "j":
                return False
            work.append((i.ops[0][1], None))
            arg = None
        elif _effect(i, reg) != "keep":
            return False
        if arg and _effect(i, arg[0]) != "keep":
            arg = None
        if i.mn == "ret":
            returned = True
        elif i.mn == "jmp" and i.ops[0][0] != "j":
            o = i.ops[0]
            if (not arg or len(o) != 6 or o[:4] != ("m", None, arg[0], 4)
                    or arg[1] >= 1024 or not 0 <= (k := o[4]+4*arg[1]-ws.base) <= len(ws.buf)-4):
                return False
            work.append((struct.unpack_from("<I", ws.buf, k)[0], None))
        else:
            work.extend((target, arg) for target in _succ(i))
    return returned


def bound(ws, w, start, ins, before):
    track = ("r", ins.ops[0][2], 32)
    if track[1] in (None, 4):
        return None
    seen, budget = set(), 2048

    def limit(a, depth):
        nonlocal budget
        budget -= 1
        if budget < 0 or a == start or a in seen or depth > 160 or a not in before:
            return None
        seen.add(a)
        high = 0
        for p in before[a]:
            if p.mn in ("xor", "sub") and p.ops == (track, track):
                continue
            if p.mn == "mov" and p.ops[0] == track and p.ops[1][0] == "i":
                high = max(high, p.ops[1][1])
                continue
            if p.mn == "adc" and p.ops == (track, track):
                # CF contributes one bit. Require an actual flag producer
                # with only integer-flag-preserving FP operations between.
                cur = p
                for _ in range(16):
                    edges = before.get(cur.addr, ())
                    if cur.addr == start or len(edges) != 1:
                        return None
                    cur = edges[0]
                    if cur.mn == "add" and cur.ops[0] == cur.ops[1] and cur.ops[0][0] == "r":
                        break
                    if cur.mn not in MNEMONICS or cur.mn == "fcomi":
                        return None
                else:
                    return None
                scale, plus = 2, 1
            elif p.mn == "inc" and p.ops == (track,):
                scale, plus = 1, 1
            elif p.mn == "call":
                prev = _prev(w, p.addr)
                if (not prev or p.addr == start or p.addr in w.labels or prev.mn != "mov"
                        or prev.ops[0][0] != "r" or prev.ops[0][2] != 32 or prev.ops[1][0] != "i"
                        or not _preserves(ws, p, (prev.ops[0][1], prev.ops[1][1]), track[1])):
                    return None
                scale, plus = 1, 0
            elif (p.mn in PLAIN or (p.mn or "").startswith("j") or p.mn == "sahf") and _effect(p, track[1]) == "keep":
                scale, plus = 1, 0
            else:
                return None
            v = limit(p.addr, depth+1)
            if v is None or v*scale+plus > 1023:
                return None
            high = max(high, v*scale+plus)
        seen.remove(a)
        return high

    result = limit(ins.addr, 0)
    return None if result is None else result+1
