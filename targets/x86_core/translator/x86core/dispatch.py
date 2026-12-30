"""Additional port switch proofs for jumps whose predecessors are separate blocks.

Use the complete predecessor set, including edges from the discovered cases.
Only an unsigned range check, a known full-width assignment or a nonzero
mask establishes a range. No scanning for plausible code pointers.
"""
from .jtable import TABLE_MAX, SAFE, _effect, _prev, _succ, _targets, _writes, const_at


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


def _special_range(w, start, ins, track):
    """Short all-path proofs for masked alignment and backwards copy tables."""
    before = {}
    for p in w.insns.values():
        for dest in _succ(p):
            before.setdefault(dest, []).append(p)

    def prior(a):
        edges = before.get(a, ())
        return edges[0] if a != start and len(edges) == 1 else None

    def taken(p, dest, mn):
        return p.mn == mn and p.ops == (("j", dest),) and dest != p.addr + p.size

    def bound(a, negated):
        if a == start or not before.get(a):
            return None
        limits = []
        for branch in before[a]:
            fall = branch.mn == "jae" and branch.addr + branch.size == a and branch.ops[0][1] != a
            if not taken(branch, a, "jb") and not (negated and fall):
                return None
            test = prior(branch.addr)
            if (not test or test.mn != ("cmp" if negated else "sub") or test.ops[0] != track
                    or test.ops[1][0] != "i" or not 1 <= test.ops[1][1] <= 1024):
                return None
            limits.append(test.ops[1][1])
        # CMP x,N / JB / NEG x -> 1-N..0. SUB x,N / JB -> -N..-1.
        return (1 - max(limits), 1) if negated else (-max(limits), 0)

    a = ins.addr
    p = prior(a)
    if p and p.mn == "neg" and p.ops == (track,):
        return bound(p.addr, True)
    if not p or p.mn == "jb":
        return bound(a, False)
    mask = None
    for _ in range(16):
        p = prior(a)
        if not p:
            return None
        if mask is not None and (taken(p, a, "jne") or
                                 (p.mn == "je" and p.addr + p.size == a and p.ops[0][1] != a)):
            test = prior(p.addr)
            if test and test.mn == "test" and test.ops == (track, mask):
                return 1, mask[1] + 1
            return None
        if p.mn == "and" and p.ops[0] == track and mask is None and p.ops[1][0] == "i":
            mask = p.ops[1]
        elif p.mn == "mov" and p.ops[0] == track and p.ops[1][0] == "r" and p.ops[1][1] != 4:
            track = p.ops[1]
        elif p.mn not in ("mov", "add", "sub", "cmp", "jb", "nop") or _effect(p, track[1]) != "keep":
            return None
        a = p.addr
    return None


def edge_table(ws, w, start, ins, lo, hi):
    if ins.addr == start:
        return None
    track = ("r", ins.ops[0][2], 32)
    ranges = [_edge(w, start, p, ins.addr, track) for p in w.insns.values() if ins.addr in _succ(p)]
    if not ranges or None in ranges:
        if ws.wide and len(ins.ops[0]) == 6:
            span = _special_range(w, start, ins, track) or _domain(w, start, ins)
            if span:
                return _targets(ws, w, ins, lo, hi, span[1], [], None, span[0])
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
        w.table_first.pop(ins.addr)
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


def variant(w, ins):
    """Recognize forms needing complete CFG revalidation, never a bound
    inferred by scanning forward through plausible code addresses."""
    from . import ranges
    from .jtable import preceding
    op = ins.ops[0]
    if len(op) != 6:
        return False
    if op[1] is not None:
        return ins.access == 2 and op[2] is None and op[4] != 0
    if op[2] is None or op[3] != 4:
        return False
    chain = preceding(w, ins, 16)
    track = ("r", op[2], 32)
    return bool(ranges.guarded_bound(op, chain) or any(
        p.mn == "adc" and p.ops == (track, track) for p in chain))


def _spill_origin(w, check, slot):
    """Identify a stored scaled copy or paired loop induction. This is
    evidence for the shape only. Recheck the live byte index before loading
    the table, since the compiler may spill it across calls."""
    stores = [i for i in w.insns.values() if i.mn == "mov" and i.ops[0] == slot]
    if len(stores) != 1 or stores[0].ops[1][0] != "r":
        return False
    r = stores[0].ops[1]
    def has(mn, *ops):
        return any(i.mn == mn and i.ops == ops for i in w.insns.values())
    if check[:4] == ("m", 4, None, 1):
        return has("mov", check, r) and has("shl", r, ("i", 2, 8))
    if check[0] != "r" or check[2] != 32 or not has("xor", check, check) or not has("inc", check):
        return False
    for i in w.insns.values():
        if i.mn == "mov" and i.ops[0] == r and i.ops[1][:4] == ("m", 4, None, 1):
            src = i.ops[1]
            if has("mov", src, check) and any(
                    has("mov", q, src) and has("add", q, ("i", 4, 32)) and has("mov", src, q)
                    for q in (("r", k, 32) for k in range(8))):
                return True
    return False


def checked_table(ws, w, start, ins, lo, hi):
    from . import carry, ranges
    from .jtable import preceding
    op, chain = ins.ops[0], preceding(w, ins, 16)
    before = {}
    for p in w.insns.values():
        for dst in _succ(p):
            before.setdefault(dst, []).append(p)
    local = ranges.guarded_bound(op, chain)
    if local:
        n, length, slot = local
        a = ins.addr
        for p in chain[:length]:
            if a == start or before.get(a) != [p] or p.addr+p.size != a:
                return None
            a = p.addr
        if slot:
            end = op[4]+4*n
            if (not lo <= op[4] < end <= start or not _spill_origin(w, chain[2].ops[0], slot)
                    or end != start and not any(w.insns[k].ops[0][4] == end for k in w.table_sizes)):
                return None
    elif op[1] is None:
        n = carry.bound(ws, w, start, ins, before)
    else:
        return None
    targets = _targets(ws, w, ins, lo, hi, n, [], None)
    if not targets or any(t in ws.functions and t != start for t in targets):
        return None
    # A case must never decode table storage, including on a later pass.
    if any(a in w.insns or a in ws.functions or a in targets for a in range(op[4], op[4]+4*n)):
        return None
    return targets


def emit_switch(w, ins):
    from .lift import rd, REG32
    a, op = ins.addr, ins.ops[0]
    cases = " ".join("case 0x%xu: goto L_%08x;" % (t, t) for t in ins.table)
    guard, fallback = "", "xb_calli(c, t, 0x%xu);" % a
    if a in w.guarded:
        n = w.table_sizes[a]
        if op[1] is None:
            test = "%s >= %du" % (REG32[op[2]], n)
        else:
            test = "(%s & 3u) || %s >= %du" % (REG32[op[1]], REG32[op[1]], 4*n)
        fallback = "xb_bad_dispatch(c);"
        guard = "if (%s) { XB_SAVE(c); %s return; } " % (test, fallback)
    return ("%s{ u32 t = %s; XB_TICK(); switch (t) { %s default: XB_SAVE(c); %s return; } }"
            % (guard, rd(op), cases, fallback))


def _refine(p, dest, check, track, lo, hi, signed):
    """Intersect a selector with a single branch. Intervals are unsigned,
    inclusive. Signed upper bounds need an independent nonnegative guard."""
    if (not check or check.mn not in ("test", "cmp") or check.ops[0] != track
            or p.addr + p.size == p.ops[0][1]):
        return lo, hi, signed
    taken = p.ops[0][1] == dest
    cc = p.mn if taken else {"ja": "jbe", "jae": "jb", "jb": "jae", "jbe": "ja",
                             "jg": "jle", "jge": "jl", "jl": "jge", "js": "jns",
                             "jne": "je", "je": "jne"}.get(p.mn)
    bits = track[-1]
    sign = 1 << (bits - 1)
    if check.mn == "test" and check.ops[1] == track:
        if cc in ("jge", "jns"):
            hi = min(hi, sign - 1)
        if cc == "je":
            hi = 0
        if cc == "jne":
            lo = max(lo, 1)
    if check.mn == "cmp" and check.ops[1][0] == "i":
        k = check.ops[1][1]
        if cc in ("jbe", "jb", "je"):
            hi = min(hi, k - (cc == "jb"))
        if cc in ("jae", "ja", "je"):
            lo = max(lo, k + (cc == "ja"))
        if cc == "jge" and k < sign:
            lo, hi = max(lo, k), min(hi, sign - 1)
        if cc in ("jl", "jle") and k < sign:
            signed = min(signed, k - (cc == "jl"))
    if hi < sign:
        hi = min(hi, signed)
    return lo, hi, signed


def _domain(w, start, ins):
    """Trace guarded subregister, reload and normalized selectors. A state
    describes the original operand, the subtraction yet to justify, and
    constraints still in force at this point on this path. Stop at a write
    we cannot invert. A cycle can only repeat an identical obligation."""
    from .ranges import _may_write
    before = {}
    for p in w.insns.values():
        for t in _succ(p):
            before.setdefault(t, []).append(p)
    roots = {start, *getattr(getattr(w, "seh", None), "roles", ())}
    todo = [(ins.addr, ("r", ins.ops[0][2], 32), 0, 0, 0xffffffff, 0xffffffff, False)]
    seen, bounds = set(), []
    while todo:
        state = todo.pop()
        if state in seen:
            continue
        seen.add(state)
        a, operand, bias, lower, upper, signed, extend = state
        if a in roots or not before.get(a) or len(seen) > 2000:
            return None
        for p in before[a]:
            track, sub, low, high, shigh, sx = operand, bias, lower, upper, signed, extend
            mn, ops = p.mn, p.ops
            if not mn:
                return None
            if mn.startswith("j") and mn != "jmp" and p.addr not in roots and len(before.get(p.addr, ())) == 1:
                low, high, shigh = _refine(p, a, before[p.addr][0], track, low, high, shigh)
            elif (mn in ("mov", "sub", "xor") and (ops[0] == track or (
                    ops[0][:2] == track[:2] and track[0] == "r" and ops[0][2] > track[2]))
                    and (ops[1][0] == "i" if mn == "mov" else ops[0] == ops[1])):
                value = ops[1][1] & ((1 << track[-1]) - 1) if mn == "mov" else 0
                if value < sub or value - sub >= TABLE_MAX or sx and value >= 1 << (track[-1] - 1):
                    return None
                low = high = value
            elif mn in ("movsx", "movzx") and ops[0] == track and track[2] == 32 and high == shigh == 0xffffffff and not low:
                track = ops[1]
                if len(track) not in (3, 6) or track[-1] not in (8, 16):
                    return None
                sx = mn == "movsx"
                high = shigh = (1 << track[-1]) - 1
            elif (mn == "and" and ops[0] == track and ops[1][0] == "i" and track[0] == "r"
                  and track[2] == 32 and ops[1][1] in (255, 65535) and not low and high == shigh == 0xffffffff):
                if ops[1][1] == 255 and track[1] >= 4:
                    return None
                track = ("r", track[1], 8 if ops[1][1] == 255 else 16)
                high = shigh = ops[1][1]
            elif mn == "mov" and ops[0] == track and len(ops[1]) in (3, 6) and ops[1][0] in ("m", "r"):
                track = ops[1]
            elif (mn in ("dec", "sub", "lea") and ops[0] == track and track[0] == "r" and track[2] == 32
                  and not sub and not low and high == shigh == 0xffffffff):
                if mn == "dec":
                    sub = 1
                elif mn == "sub" and ops[1][0] == "i":
                    sub = ops[1][1]
                elif mn == "lea" and ops[1][1] is not None and ops[1][2] is None:
                    sub = (-ops[1][4]) & 0xffffffff
                    track = ("r", ops[1][1], 32)
                else:
                    return None
            elif (_may_write(p, track) or mn in ("call", "int2d") and track[0] == "m"
                  or track[0] == "r" and track[1] == 4 and mn in ("push", "pop", "enter", "leave", "call")):
                return None
            if track[0] == "r" and (track[1] == 4 or track[2] == 8 and track[1] >= 4):
                return None
            if low > high:
                continue
            if (low >= sub and high - sub < TABLE_MAX and (not sx or high < 1 << (track[-1] - 1))
                    and (high < (1 << track[-1]) - 1 or low == high)):
                bounds.append((low - sub, high - sub + 1))
                continue
            todo.append((p.addr, track, sub, low, high, shigh, sx))
    if bounds:
        return min(v[0] for v in bounds), max(v[1] for v in bounds)
    return None
