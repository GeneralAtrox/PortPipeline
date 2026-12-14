"""Additional port switch proofs for jumps whose predecessors are separate blocks.

Use the complete predecessor set, including edges from the discovered cases.
Only an unsigned range check, a known full-width assignment or a nonzero
mask establishes a range. No scanning for plausible code pointers.
"""
from .jtable import SAFE, _prev, _succ, _targets, _writes, const_at


def _edge(w, start, p, dest, track, depth=0):
    if depth > 16:
        return None
    # Index range on one outgoing edge, upper end exclusive.
    if p.mn == "mov" and p.ops[0] == track and p.ops[1][0] == "i":
        return 0, p.ops[1][1] + 1
    if p.mn in ("xor", "sub") and p.ops == (track, track):
        return 0, 1
    if p.addr == start or p.addr in w.labels:
        return None
    prior = _prev(w, p.addr)
    if prior is None or p.addr not in _succ(prior):
        return None
    if (p.mn == "jmp" and p.ops[0] == ("j", dest)) or (p.mn in SAFE and not _writes(p, track)):
        return _edge(w, start, prior, p.addr, track, depth + 1)
    taken = p.ops and p.ops[0] == ("j", dest)
    if taken and p.addr + p.size == dest:
        return None
    if (p.mn == "je" and not taken and prior.mn == "and" and prior.ops[0] == track
            and prior.ops[1][0] == "i"):
        return 1, prior.ops[1][1] + 1
    if p.mn not in (("jb", "jbe") if taken else ("ja", "jae")):
        return None
    if prior.mn != "cmp" or prior.ops[0] != track:
        return None
    rhs = prior.ops[1]
    if rhs[0] == "i":
        bound = rhs[1]
    elif rhs[0] == "r" and rhs[2] == 32 and rhs[1] != 4:
        bound = const_at(w, start, prior.addr, rhs[1])
    else:
        return None
    if bound is not None:
        return 0, bound + (p.mn in ("ja", "jbe"))
    return None


def edge_table(ws, w, start, ins, lo, hi):
    if ins.addr == start:
        return None
    track = ("r", ins.ops[0][2], 32)
    ranges = [_edge(w, start, p, ins.addr, track) for p in w.insns.values() if ins.addr in _succ(p)]
    if not ranges or None in ranges:
        return _spill_table(ws, w, start, ins, lo, hi, track)
    first, n = min(r[0] for r in ranges), max(r[1] for r in ranges)
    return _targets(ws, w, ins, lo, hi, n, [], None, first)


def _spill_table(ws, w, start, ins, lo, hi, track):
    """Recover a physically delimited tail table after a selector reload.

    The compiler may branch straight to the jump for a known case, and
    reload a spilled selector after the range check on another edge.
    The compare alone cannot prove the stack value. Require a matching
    table extent and local cases, then recheck its boundary after walking.
    Unknown runtime destinations still use the ordinary indirect call.
    """
    load = _prev(w, ins.addr)
    if (not load or load.mn != "mov" or load.ops[0] != track
            or load.ops[1][:4] != ("m", 4, None, 1) or len(load.ops[1]) != 6
            or load.addr in w.labels or ins.addr not in w.labels):
        return None
    guard = _prev(w, load.addr)
    if not guard or guard.mn != "ja" or guard.addr in w.labels:
        return None
    cmp = _prev(w, guard.addr)
    if not cmp or cmp.mn != "cmp" or cmp.ops[0] != track or cmp.ops[1][0] != "i":
        return None
    table, n = ins.ops[0][4], cmp.ops[1][1] + 1
    if table & 3 or not start < ins.addr < table < hi or table + n * 4 not in ws.functions:
        return None
    targets = _targets(ws, w, ins, ins.addr + ins.size, table, n, [], None)
    if targets is None:
        return None
    if len(targets) < 2 or targets[0] != ins.addr + ins.size:
        w.chains.pop(ins.addr)
        w.table_sizes.pop(ins.addr)
        return None
    if ins.table is not None:
        last = _prev(w, table)
        if not last or last.mn not in ("ret", "jmp") or any(t not in w.insns for t in targets):
            return None
    return targets


def closed_table(ws, w, start, ins):
    """Port-only inline table whose initial bound led to a loop back to its guard.

    The verifier can lose a register constant on the loop. Like inline_dispatch,
    use the physical extent only when the entire table is delimited. An unknown
    target is still dispatched through xb_calli, never clamped to a case.
    """
    table = ins.ops[0][4]
    end = table + 4 * w.table_sizes[ins.addr]
    last = w.insns[max(w.insns)]
    if (last.addr + last.size != table or last.mn not in ("jmp", "ret")
            or end not in ws.functions or min(ins.table) != ins.addr + ins.size
            or not all(start <= t < table and t in w.insns for t in ins.table)):
        return False
    guards = [p for p in w.insns.values() if ins.addr in _succ(p)]
    if len(guards) != 1:
        return False
    guard = guards[0]
    if guard.addr in w.labels or guard.mn != "jbe" or guard.ops[0] != ("j", ins.addr):
        return False
    cmp = _prev(w, guard.addr)
    return (cmp is not None and cmp.mn == "cmp" and cmp.ops[0] == ("r", ins.ops[0][2], 32)
            and cmp.ops[1][0] == "r" and cmp.ops[1][2] == 32
            and const_at(w, start, cmp.addr, cmp.ops[1][1]) is None)
