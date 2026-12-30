"""Post-lift, target-independent leaf analysis. No change to the translator or its C cache.

Nearest existing: inline.py takes abnormal frames into a caller during walk. Here we
require the opposite, including identical stack facts on every path to a join.
"""
from dataclasses import dataclass

from .. import lift, lift_sse
from ..jtable import _succ

INTEGER = set("""
mov movzx movsx lea push pop leave nop add sub adc sbb cmp test and or xor inc dec
neg not shl shr sar rol ror clc stc cmc bswap ret
""".split())
SSE = set(lift_sse.HANDLERS) - {"rcpps", "rcpss", "rsqrtps", "rsqrtss"}
X87 = set("""
fld fild fst fist fld1 fldz fadd fsub fsubr fmul fdiv fdivr fxch fabs fchs
fsqrt fcom fcomi ftst fnstsw fnstcw frndint fnop
""".split())


@dataclass(frozen=True)
class Summary:
    addr: int
    purge: int
    edges: dict
    flags: dict
    xmm: bool
    x87_peak: int
    code: tuple


def immutable(ws, pc):
    sec = ws.section(pc)
    if not sec or "flags" not in sec:
        return False
    write, execute = (0x80000000, 0x20000000) if ws.info.get("platform") == "win32_x86" else (1, 4)
    return bool(sec["flags"] & execute and not sec["flags"] & write)


def _frame(i, sp, bp):
    mn, ops = i.mn, i.ops
    if mn == "push":
        return (sp - 4, bp) if lift.nb(ops[0]) == 32 else (None, None)
    if mn == "pop":
        if lift.nb(ops[0]) != 32 or ops[0][:2] == ("r", 4):
            return None, None
        return sp + 4, None if ops[0][:2] == ("r", 5) else bp
    if mn == "leave":
        return (bp + 4 if bp is not None else None), None
    # The allow-list has no other implicit writes to SP/BP or second destinations.
    if not ops or not isinstance(ops[0], tuple) or ops[0][0] != "r" or mn in ("cmp", "test"):
        return sp, bp
    _, dst, width = ops[0]
    if dst not in (4, 5) or width == 8:  # ah/ch
        return sp, bp
    value = None
    if width == 32 and len(ops) == 2:
        src = ops[1]
        if mn == "mov" and src[0] == "r":
            value = {4: sp, 5: bp}.get(src[1])
        elif mn in ("sub", "add") and src[0] == "i":
            base = sp if dst == 4 else bp
            if base is not None:
                value = base + (1 if mn == "add" else -1) * _signed(src[1])
        elif mn == "lea" and src[2] is None:
            base = {4: sp, 5: bp}.get(src[1])
            if base is not None:
                value = base + _signed(src[4])
    return (value, bp) if dst == 4 else (sp, value)


def _signed(v):
    return v - (1 << 32) if v & 0x80000000 else v


def _return_store(i, sp, bp):
    """Reject direct writes through known frame offsets into the saved return PC."""
    if not i.ops or not isinstance(i.ops[0], tuple) or i.ops[0][0] != "m":
        return False
    if i.mn in ("cmp", "test", "push", "fld", "fild", "fcom", "ficom"):
        return False
    _, base, index, _, disp, width = i.ops[0][:6]
    origin = {4: sp, 5: bp}.get(base)
    if index is not None or origin is None:
        return False
    start = origin + _signed(disp) + (4 if i.mn == "pop" and base == 4 else 0)
    return start < 4 and start + width // 8 > 0


def analyze(ws, result, excluded=()):
    """Return (summary, None) or (None, first refusal). Never infer edges from C."""
    start, w = result.addr, result.walk
    if start not in ws.functions or start in excluded or not immutable(ws, start):
        return None, "binding or mutable code"
    if not 1 <= len(w.insns) <= 20:
        return None, "size"
    if w.inlined or w.kernel or w.calls or any(i.mn == "call" for i in w.insns.values()):
        return None, "call or import"
    if w.falls or w.tails or w.jtails or w.itail or w.table_sizes or any(
            i.table is not None for i in w.insns.values()):
        return None, "tail or table"
    if result.blockers or not result.c or lift.PLANT:
        return None, "unsupported lift"
    states, edges, code, peak = {start: (0, None, 0)}, {}, [], 0
    end = ws.limit(start)
    for pc, i in sorted(w.insns.items()):
        if pc not in states or pc + i.size > end or pc in excluded or i.inline:
            return None, "outside body"
        sp, bp, depth = states[pc]
        mn = i.mn
        # Mandatory F3 on scalar SSE is an opcode selector, never a string loop.
        if i.lock or (i.rep and not (i.rep == 0xf3 and mn in SSE)) or i.stop:
            return None, "prefix or trap"
        if mn in ("ret", "leave", "push", "pop") and ws.buf[pc - ws.base] in (0x66, 0x26, 0x2e, 0x36, 0x3e, 0x64):
            return None, "stack width"
        if mn not in INTEGER | SSE | X87 and not (mn.startswith("j") and i.ops[0][0] == "j"):
            return None, "unknown effects"
        for o in i.ops:
            if isinstance(o, tuple) and o[0] == "m" and (len(o) > 6 or (
                    o[1] is None and o[2] is None and ws.is_import_slot(o[4]))):
                return None, "segment or import"
        if i.fx is not None:
            need, delta = i.fx
            if delta is None or need > depth or not 0 <= depth + delta <= 8:
                return None, "x87 stack"
            if mn == "fst" and i.ops[0][0] == "st" and i.ops[0][1] >= depth:
                return None, "x87 stack"
            depth += delta
            peak = max(peak, depth)
        if _return_store(i, sp, bp):
            return None, "return slot"
        sp, bp = _frame(i, sp, bp)
        if sp is None or sp > 0 or (mn == "ret" and sp):
            return None, "ESP"
        if mn == "ret" and depth:
            return None, "x87 stack"
        if pc not in result.flags:
            return None, "unknown flags"
        edges[pc] = tuple(_succ(i))
        if not edges[pc] and mn != "ret":
            return None, "nonlocal exit"
        for target in edges[pc]:
            if target <= pc or target not in w.insns:
                return None, "backward or open edge"
            if states.setdefault(target, (sp, bp, depth)) != (sp, bp, depth):
                return None, "stack join"
        offset = pc - ws.base
        code.append((pc, ws.buf[offset:offset+i.size].hex()))
    if len(w.rets) != 1 or None in w.rets:
        return None, "purge"
    return Summary(start, next(iter(w.rets)), edges, dict(result.flags), result.uses_xmm, peak, tuple(code)), None
