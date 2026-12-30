"""Prove a byte run-length dispatch with four alignment variants per count.

CL overwrites only a byte. Prove that the upper 24 bits are zero
on entry and on every iteration, including every possible case edge.
"""
from .jtable import _effect, _succ, _targets, preceding

ECX, CL = ("r", 1, 32), ("r", 1, 8)
EAX, EBP = ("r", 0, 32), ("r", 5, 32)


def shape(w, start, i):
    """Return the eligible byte interval, exclusive end. No interior entry."""
    op = i.ops[0]
    chain = preceding(w, i, 7)
    if len(op) != 6 or op[3] != 4 or len(chain) < 3:
        return None
    if op[1:3] == (None, 0):
        lea, inc, mask = chain[:3]
        if (lea.mn != "lea" or lea.ops != (EAX, ("m", 0, 1, 4, 0, 32))
                or mask.mn != "and" or mask.ops != (EAX, ("i", 3, 32))
                or inc.mn != "inc" or inc.ops != (("r", 6, 32),)):
            return None
        n, interval = 3, (0, 256)
    elif op[1:3] == (0, 5) and len(chain) == 7:
        mask, copy, shift, count, zero, sign, test = chain
        if ([p.mn for p in chain] != ["and", "mov", "shl", "mov", "je", "js", "or"]
                or mask.ops != (EBP, ("i", 3, 32)) or copy.ops[0] != EBP
                or shift.ops != (EAX, ("i", 4, 8)) or count.ops != (EAX, ECX)
                or test.ops != (CL, CL)):
            return None
        n, interval = 7, (1, 128)
    else:
        return None
    if all(p.addr != start and p.addr not in w.labels for p in [i, *chain[:n-1]]):
        return interval


def bounded(w, start, site):
    """Forward fixed point over two facts. ECX fits a byte, or the
    preceding instruction set ZF exactly when full ECX became zero.
    No assumption about the correspondence between slots and cases.
    func.walk repeats this proof with the complete CFG before emission.
    """
    if w.seh or w.inlined or w.calls or w.skip:
        return False
    seen, todo, reached = set(), [(start, False, False)], False
    while todo:
        a, byte, zero_test = todo.pop()
        if (a, byte, zero_test) in seen or a not in w.insns:
            continue
        seen.add((a, byte, zero_test))
        p = w.insns[a]
        if a == site:
            if not byte:
                return False
            reached = True
        if p.mn == "je" and zero_test:
            todo.append((p.ops[0][1], True, False))
            todo.append((a+p.size, byte, False))
            continue
        effect = _effect(p, 1)
        if isinstance(effect, int):
            byte = effect < 256
        elif effect != "keep":
            if p.mn == "and" and p.ops[0] == ECX and p.ops[1][0] == "i":
                byte = p.ops[1][1] < 256
            elif p.mn not in ("or", "mov", "neg") or p.ops[0] != CL:
                byte = False
        zero_test = (p.mn == "dec" and p.ops == (ECX,) or
                     p.mn == "shr" and p.ops == (ECX, ("i", 2, 8)))
        todo.extend((t, byte, zero_test) for t in _succ(p))
    return reached


def table(ws, w, start, ins, lo, hi):
    interval = shape(w, start, ins)
    if interval and bounded(w, start, ins.addr):
        first, end = interval
        return _targets(ws, w, ins, lo, hi, end*4, [], None, first*4)
