"""Revalidate guarded switches with pointer-only table cells withdrawn."""
from x86core import func
from x86core.jtable import preceding
from x86core.narrow import cached


def replay(finder, ws, owner, walk):
    # A weak case can be catalogued before its owner. The production
    # dispatch proof quite properly rejects jumps into other functions.
    # Retry only when the proposed slots are the sole evidence for them.
    if not walk.blockers.get("jmp [jump table]: bounds not proven"):
        return walk
    for a in sorted(walk.guarded.intersection(walk.table_sizes)):
        i = walk.insns[a]
        if not cached(i.ops[0], preceding(walk, i, 16)):
            continue
        lo, n = i.ops[0][4], walk.table_sizes[a]
        slots = set(range(lo, lo+4*n, 4))
        targets = {finder.t.u32(p) for p in slots}
        cases = targets.intersection(ws.functions) - {owner}
        if (not cases or any(finder.ev[t] != {"pointer"} for t in cases)
                or any(p not in slots and t in cases for p, t in finder.words.items())):
            continue
        functions, ws.functions = ws.functions, ws.functions.copy()
        for t in cases:
            del ws.functions[t]
        starts = ws.starts
        try:
            ws.starts = [t for t in starts if t not in cases]
            proof = func.walk(ws, owner, checked=False)
        finally:
            ws.functions = functions
            ws.starts = starts
        if (not proof.blockers and proof.table_sizes.get(a) == n and a in proof.guarded
                and set(proof.insns[a].table or ()) == targets):
            return proof
    return walk
