"""How many argument bytes each call of unknown target removes (a virtual call, an import, a callee whose own returns do
not tell), read from the caller (Workspace.wide): a function leaves with the stack pointer it was entered with, and every
path into an address has the same depth. The walk is followed with the unknown amounts as variables, which gives linear
equations; what they leave open takes the bytes pushed just before the call, without the registers the function saves.

The judge's mocked callee needs a number. Any is legal, both sides use the same one, but a wrong one unbalances the stack
and the vectors are lost. Nearest existing: xbref/machine.guess_purge, which counts pushes while vectors run and takes
the saved registers of a short prologue for arguments; it still answers for what is left None here."""
import itertools
from fractions import Fraction

from .jtable import _effect, _prev, _succ

SAVED, TRIES, MAX_ARGS = (3, 5, 6, 7), 600, 256
NEUTRAL = ("push", "mov", "lea", "xor", "movzx", "movsx", "nop", "fld", "movss")


def _add(e, n, var=None):
    c, v = e
    if var is not None:
        v = dict(v)
        v[var] = v.get(var, 0) + 1
    return c + n, v


def _imm(o):
    return o[1] - ((o[1] >> 31) << 32)


def _equations(w, start, known):
    """[(constant, {site: count})], each zero, of the paths from start. known(ins): bytes, or the variable's name."""
    eqs, seen, work = [], {}, [(start, (0, {}), None)]
    while work:
        a, sp, bp = work.pop()
        i = w.insns.get(a)
        if i is None:  # the next function: a tail call
            if sp is not None:
                eqs.append(sp)
            continue
        if a in seen:
            for x, y in zip(seen[a], (sp, bp)):
                if x is not None and y is not None and x != y:
                    v = dict(x[1])
                    for k, n in y[1].items():
                        v[k] = v.get(k, 0) - n
                    eqs.append((x[0] - y[0], v))
            continue
        seen[a] = (sp, bp)
        mn, o = i.mn, i.ops
        if mn == "ret":
            if sp is not None and a not in w.inlined:
                eqs.append(sp)
            continue
        if mn == "call":
            n = None if i.inline else known(i)
            sp = None if i.inline or sp is None else _add(sp, n) if isinstance(n, int) else _add(sp, 0, n)
            if i.inline:
                work.append((a + i.size, None, None))
                continue
        elif mn == "jmp" and o[0][0] != "j" and i.table is None:
            if sp is not None:
                eqs.append(sp)
            continue
        elif mn in ("pushseg", "popseg"):
            sp = sp and _add(sp, (-1 if mn == "pushseg" else 1) * (o[0][2] // 8))
        elif mn == "push":
            sp = sp and _add(sp, -(o[0][5 if o[0][0] == "m" else 2] // 8))
        elif mn == "pop":
            sp = sp and _add(sp, o[0][5 if o[0][0] == "m" else 2] // 8)
            bp = None if o[0][:2] == ("r", 5) else bp
            sp = None if o[0][:2] == ("r", 4) else sp
        elif mn == "leave":
            sp, bp = bp and _add(bp, 2 if o else 4), None
        elif mn in ("pushad", "popad"):
            sp = sp and _add(sp, -32 if mn == "pushad" else 32)
            if mn == "popad":
                bp = None
        elif mn in ("pushfd", "popfd"):
            n = 2 if o else 4
            sp = sp and _add(sp, -n if mn == "pushfd" else n)
        else:
            for r in (4, 5):
                if mn is not None and _effect(i, r) == "keep":
                    continue
                v = None
                if mn in ("add", "sub") and o[1][0] == "i" and o[0][2] == 32:
                    v = sp if r == 4 else bp
                    v = v and _add(v, _imm(o[1]) if mn == "add" else -_imm(o[1]))
                elif mn == "mov" and o[1][:2] in (("r", 4), ("r", 5)):
                    v = sp if o[1][1] == 4 else bp
                elif mn == "lea" and o[1][1] in (4, 5) and o[1][2] is None:
                    v = sp if o[1][1] == 4 else bp
                    v = v and _add(v, o[1][4] - ((o[1][4] >> 31) << 32))
                sp, bp = (v, bp) if r == 4 else (sp, v)
        work.extend((t, sp, bp) for t in _succ(i))
        if a in w.falls:
            work.append((w.falls[a], sp, bp))
    return eqs


def _pushed(w, start, at):
    """The bytes pushed in the run before the call at `at`, without the registers the function's first code saves."""
    saves, written, a = set(), set(), start
    while a in w.insns:
        i = w.insns[a]
        if i.mn == "push" and i.ops[0][0] == "r" and i.ops[0][1] in SAVED and i.ops[0][1] not in written:
            saves.add(a)
            written.add(i.ops[0][1])
        if i.mn is None or i.mn in ("ret", "call", "jmp") or i.mn[0] == "j":
            break
        written |= {r for r in SAVED if _effect(i, r) != "keep"}
        a += i.size
    n, p = 0, _prev(w, at)
    while p is not None and p.mn in NEUTRAL and p.addr + p.size not in w.labels:
        if p.mn == "push" and p.addr not in saves:
            n += p.ops[0][2] // 8 if p.ops[0][0] == "r" else 4
        p = _prev(w, p.addr)
    return n


def _reduce(eqs):
    """Gaussian elimination: {pivot: (constant, {free: factor})}."""
    rows = {}
    for c, v in eqs:
        c, v = Fraction(c), {k: Fraction(n) for k, n in v.items() if n}
        for k in [k for k in v if k in rows]:
            f = v.pop(k)
            c += f * rows[k][0]
            for j, n in rows[k][1].items():
                v[j] = v.get(j, 0) + f * n
        v = {k: n for k, n in v.items() if n}
        if not v:
            continue
        p = min(v, key=str)
        f = v.pop(p)
        new = (-c / f, {k: -n / f for k, n in v.items()})
        for k, (rc, rv) in list(rows.items()):
            if p in rv:
                g = rv.pop(p)
                for j, n in new[1].items():
                    rv[j] = rv.get(j, 0) + g * n
                rows[k] = (rc + g * new[0], {j: n for j, n in rv.items() if n})
        rows[p] = new
    return rows


def solve(w, start, purges, sites):
    """({callee: bytes}, {site: bytes}) for the entries of purges and sites that are None."""
    def known(i):
        t = i.ops[0][1] if i.ops[0][0] == "j" else None
        n = purges.get(t) if t is not None else sites.get(i.addr)
        return n if n is not None else ("T", t) if t is not None else ("S", i.addr)

    calls = {}
    for i in w.insns.values():
        if i.mn == "call" and not i.inline and not isinstance(known(i), int):
            calls.setdefault(known(i), i.addr)
    if not calls:
        return {}, {}
    rows = _reduce(_equations(w, start, known))
    free = sorted((k for k in calls if k not in rows), key=str)
    guess = {k: _pushed(w, start, a) for k, a in calls.items()}
    options = [sorted(range(0, guess[k] + 20, 4), key=lambda n, g=guess[k]: abs(n - g)) for k in free]
    best = None
    for pick in itertools.islice(itertools.product(*options), TRIES):
        val = dict(zip(free, pick))
        for k, (c, v) in rows.items():
            val[k] = c + sum(n * val.get(j, 0) for j, n in v.items())
        bad = sum(1 for n in val.values() if n < 0 or n > MAX_ARGS or n % 4)
        cost = (bad, sum(abs(n - guess.get(k, 0)) for k, n in val.items()))
        if best is None or cost < best[0]:
            best = cost, val
    val = {k: int(n) for k, n in best[1].items() if n >= 0 and n <= MAX_ARGS and n % 4 == 0 and k in calls}
    return ({k[1]: n for k, n in val.items() if k[0] == "T"}, {k[1]: n for k, n in val.items() if k[0] == "S"})
