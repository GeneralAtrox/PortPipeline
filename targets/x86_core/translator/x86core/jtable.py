"""The bounds proof of a jump table (jmp [reg*4 + table]) for func.walk: which entries the code before the jump lets
the index reach. Split from func.py; same rules. A bound held in a register (cmp x, reg) is proven after the walk by
const_at: the register holds one constant on every path into the compare."""
import struct


# The x87 reads only change x87 state. The other instructions write only their first
# operand or the stack. None of these change the integer flags used by a range check.
X87_READS = ("fld", "fadd", "fsub", "fmul", "fdiv")
SAFE = ("mov", "movzx", "movsx", "lea", "push", "pop", "nop", "fst") + X87_READS


def _reg(o):
    return o[1] - 4 if o[2] == 8 and o[1] >= 4 else o[1]


def _writes(p, track):
    """Whether instruction p (one of SAFE) may change the value operand track names."""
    if p.mn == "nop" or p.mn in X87_READS:
        return False
    d = p.ops[0]
    if track[0] == "r":
        return p.mn != "push" and d[0] == "r" and _reg(d) == track[1]
    if p.mn == "push" or d[0] == "m":
        return True
    return d[0] == "r" and (_reg(d) in (track[1], track[2]) or (p.mn == "pop" and 4 in (track[1], track[2])))


def _prev(w, a):
    """The walked instruction that ends where a starts."""
    for k in range(1, 16):
        p = w.insns.get(a - k)
        if p is not None and p.addr + p.size == a:
            return p
    return None


def _table(ws, w, ins, lo, hi, *, port=False):
    """Targets of jmp [reg*4 + table] when its bounds are proven by the code just before it. Walking back from the
    jump, the index is followed through plain copies (mov reg, reg/[slot]) and one byte table (movzx reg,
    byte [reg2 + bytes]) to its bound: and reg, K (K + 1 entries), or cmp x, N with ja (N + 1) or jae (N) whose
    fall-through leads here, with nothing between that writes x or the flags. Every target must lie in the section.
    None: not proven, the function stays untranslated. walk() refuses the proof afterwards if any instruction after
    the compare turns out to be a jump target (w.chains)."""
    o = ins.ops[0]
    track, bytes_at, chain, branch, n = ("r", o[2], 32), None, [], None, None
    equal_edge = None
    p = _prev(w, ins.addr)
    # A short forward jump may skip alignment bytes before the dispatch.
    # Keep it in the proof chain so other edges into the dispatch are checked.
    if port and ins.addr in w.labels:
        for addr in range(ins.addr - 1, ins.addr - 16, -1):
            jump = w.insns.get(addr)
            if jump is not None and jump.mn == "jmp" and jump.ops[0] == ("j", ins.addr):
                chain.append(addr)
                p = _prev(w, addr)
                break
    # The compiler can schedule x87 stack spills between the compare and its
    # branch. Give those flag-preserving instructions room in the lookback.
    for _ in range(32):
        if p is None:
            return None
        if branch is None:
            if p.mn == "and" and p.ops[0] == track and p.ops[1][0] == "i" and bytes_at is None:
                n = p.ops[1][1] + 1
                break
            if p.mn in ("ja", "jae"):
                if p.ops[0][1] == ins.addr:
                    return None
                branch = p.mn
            elif p.mn not in SAFE:
                # Once the range branch has run, register-zeroing may change
                # flags as long as it leaves the bounded operand intact.
                if p.mn != "xor" or p.ops[0][0] != "r" or p.ops[0] != p.ops[1] or _writes(p, track):
                    return None
            elif _writes(p, track):
                src = p.ops[1] if len(p.ops) > 1 else None
                if (p.mn == "movzx" and track[0] == "r" and p.ops[0] == track and bytes_at is None and src[0] == "m"
                        and src[5] == 8 and src[1] is not None and src[2] is None and len(src) == 6):
                    bytes_at, track = src[4], ("r", src[1], 32)
                elif p.mn == "mov" and p.ops[0] == track and src[0] in "rm" and len(src) == (3 if src[0] == "r" else 6) \
                        and (src[2] if src[0] == "r" else src[5]) == 32:
                    track = src
                else:
                    return None
        else:
            if p.mn == "cmp" and p.ops[0] == track and p.ops[1][0] == "i":
                n = p.ops[1][1] + (1 if branch == "ja" else 0)
                break
            if p.mn == "cmp" and p.ops[0] == track and p.ops[1][0] == "r" and p.ops[1][2] == 32 and p.ops[1][1] != 4:
                if equal_edge is not None:
                    return None
                return ("reg", p.addr, p.ops[1][1], branch, list(chain), bytes_at)  # walk() proves the register
            # The equality case may skip flag-preserving setup and reach the
            # same dispatch. It shares the inclusive bound from the compare.
            if branch == "ja" and equal_edge is None and p.mn == "je" and p.ops[0][1] == ins.addr:
                if bytes_at is not None or track != ("r", o[2], 32):
                    return None
                equal_edge = p.addr
            elif p.mn not in SAFE or _writes(p, track):
                return None
        chain.append(p.addr)
        p = _prev(w, p.addr)
    targets = _targets(ws, w, ins, lo, hi, n, chain, bytes_at)
    if targets is not None and equal_edge is not None:
        w.table_equal[ins.addr] = equal_edge
    return targets


TABLE_MAX = 4096


def _mapped(ws, addr, size):
    sec = ws.section(addr)
    return (sec is not None and size > 0 and addr + size <= 1 << 32
            and addr + size <= sec["va"] + min(sec["rawsize"], sec["vsize"]))


def _targets(ws, w, ins, lo, hi, n, chain, bytes_at, first=0):
    o = ins.ops[0]
    # A borrow or a negated small count can address slots before the
    # displacement. Check the actual byte interval, including its low end.
    if len(o) != 6 or n is None or not -1024 <= first < n <= TABLE_MAX or n - first > TABLE_MAX:
        return None
    byte_end = None
    if bytes_at is not None:
        off = bytes_at - ws.base
        if first or not 0 <= off <= len(ws.buf) - n or not _mapped(ws, bytes_at, n):
            return None
        byte_end = bytes_at + n
        n = max(ws.buf[off:off + n]) + 1
    off = o[4] - ws.base
    if off + first * 4 < 0 or off + 4 * n > len(ws.buf):
        return None
    if not _mapped(ws, o[4] + first * 4, (n - first) * 4):
        return None
    targets = sorted(set(struct.unpack_from("<%dI" % (n - first), ws.buf, off + first * 4)))
    if not all(lo <= t < hi for t in targets):
        return None
    w.chains[ins.addr] = chain + [ins.addr]
    w.table_sizes[ins.addr] = n
    w.table_first[ins.addr] = first
    if byte_end is not None:
        w.byte_tables[ins.addr] = (bytes_at, byte_end)
    return targets


def _taken_bound(w, branch, track):
    if branch.mn not in ("jb", "jbe") or branch.addr in w.labels:
        return None
    check = _prev(w, branch.addr)
    while check is not None and check.mn in SAFE and not _writes(check, track):
        if check.addr in w.labels:
            return None
        check = _prev(w, check.addr)
    if check is not None and check.mn == "cmp" and check.ops[0] == track and check.ops[1][0] == "i":
        return check.ops[1][1] + (branch.mn == "jbe")
    return None


def taken_dispatch(ws, w, ins, lo, hi):
    """A separate dispatch block entered on the taken edge of an unsigned bound check."""
    track = ("r", ins.ops[0][2], 32)
    entry = ins
    while entry.addr not in w.labels:
        entry = _prev(w, entry.addr)
        if entry is None or entry.mn not in SAFE or _writes(entry, track):
            return None
    for branch in w.insns.values():
        if not branch.ops or branch.ops[0] != ("j", entry.addr):
            continue
        targets = _targets(ws, w, ins, lo, hi, _taken_bound(w, branch, track), [], None)
        if targets is not None:
            w.table_taken.add(ins.addr)
            return targets
    return None


def inline_dispatch(ws, w, ins, start):
    """Recognize a port-only dispatcher that loads an index and jumps through its own trailing table."""
    first = w.insns[start]
    index, table = ins.ops[0][2], ins.ops[0][4]
    case_start, end = ins.addr + ins.size, ws.limit(start)
    if (first.mn != "mov" or first.ops[0] != ("r", index, 32) or first.ops[1][0] != "m"
            or first.addr + first.size != ins.addr or table & 3 or not case_start < table < end
            or end - table > 4096):
        return None
    data = ws.buf[table - ws.base:end - ws.base].rstrip(b"\x90\xcc")
    if len(data) % 4:
        return None
    entries = {target for (target,) in struct.iter_unpack("<I", data)}
    if len(entries) < 2 or min(entries) != case_start or any(t >= table or t in ws.functions for t in entries):
        return None
    return sorted(entries)


TOP, KEEP = "top", "keep"
LOOPS = ("loop", "loope", "loopne")
IMPLICIT = {**dict.fromkeys(("aaa", "aas", "daa", "das", "aad", "aam"), (0,)), "pushad": (4,), "popad": tuple(range(8)),
            "cdq": (2,), "cwd": (2,), "cwde": (0,), "cbw": (0,), "mul": (0, 2), "div": (0, 2), "idiv": (0, 2),
            "rdtsc": (0, 2), "cpuid": (0, 1, 2, 3), "cmpxchg": (0,), "cmpxchg8b": (0, 2), "lahf": (0,), "xlatb": (0,), "in": (0,), "salc": (0,), "fnstsw": (0,), "call": (0, 1, 2),
            "loop": (1,), "loope": (1,), "loopne": (1,), "leave": (5,), "enter": (5,)}
# call: the registers the calling convention gives the callee; leave and enter write ebp without naming it
STRING = ("movs", "stos", "lods", "scas", "cmps", "ins", "outs")
NOWRITE = ("cmp", "test", "push", "bt", "nop", "ret", "call")


def _effect(p, r):
    """What instruction p leaves in 32-bit register r: KEEP (not written), an exact constant, or TOP."""
    mn = p.mn
    if mn is None or r in IMPLICIT.get(mn, ()) or (mn == "imul" and len(p.ops) == 1 and r in (0, 2)):
        return TOP
    if mn == "mov" and p.ops[0] == p.ops[1]:
        return KEEP
    if mn == "movs":
        return TOP if r in (6, 7) or (r == 1 and p.rep) else KEEP
    if (p.rep or mn in STRING) and r in (0, 1, 6, 7):
        return TOP
    for k, o in enumerate(p.ops):
        if not isinstance(o, tuple) or o[0] != "r" or _reg(o) != r:
            continue
        if k == 0 and not (mn[0] == "j" or mn in NOWRITE):
            if mn == "mov" and o[2] == 32 and p.ops[1][0] == "i":
                return p.ops[1][1] & 0xFFFFFFFF
            return 0 if mn in ("xor", "sub") and o[2] == 32 and len(p.ops) > 1 and p.ops[1] == o else TOP
        if k > 0 and mn in ("xchg", "xadd", "cmpxchg"):
            return TOP
    return KEEP


def _succ(p):
    mn, nxt = p.mn, p.addr + p.size
    if mn is None:
        return [] if p.stop else [nxt]
    if mn == "ret" or p.stop:
        return []
    if mn == "jmp":
        return [p.ops[0][1]] if p.ops[0][0] == "j" else list(p.table or [])
    if (mn[0] == "j" or mn in LOOPS) and p.ops[0][0] == "j":
        return [nxt, p.ops[0][1]]
    return [nxt]


def _guarded_dispatch(w, start, branch, dispatch):
    """An unsigned branch into the dispatch must independently bound its index."""
    if branch.mn == "je" and branch.ops[0] == ("j", dispatch):
        # Optional selector: if the object is absent the index stays zero,
        # otherwise a subsequent unsigned comparison guards the loaded value.
        index = w.insns[dispatch].ops[0][2]
        return const_at(w, start, branch.addr, index) == 0
    if branch.mn not in ("jb", "jbe") or branch.ops[0] != ("j", dispatch) or branch.addr in w.labels:
        return False
    cmp = _prev(w, branch.addr)
    index = w.insns[dispatch].ops[0][2]
    if not cmp or cmp.mn != "cmp" or cmp.ops[0] != ("r", index, 32):
        return False
    bound = cmp.ops[1]
    if bound[0] not in ("i", "r"):
        return False
    n = bound[1] if bound[0] == "i" else const_at(w, start, cmp.addr, bound[1])
    return n is not None and 0 <= n + (branch.mn == "jbe") <= w.table_sizes[dispatch]


def _valid_taken_chain(w, start, dispatch):
    track = ("r", w.insns[dispatch].ops[0][2], 32)
    addr = dispatch
    while addr != start:
        incoming = [p for p in w.insns.values() if addr in _succ(p)]
        previous = None
        for p in incoming:
            if p.mn in SAFE and not _writes(p, track):
                previous = p.addr
                continue
            if p.addr == start or not p.ops or p.ops[0] != ("j", addr):
                return False
            bound = _taken_bound(w, p, track)
            if bound is None or bound > w.table_sizes[dispatch]:
                return False
        if previous is None:
            return bool(incoming)
        addr = previous
    return False


def valid_chain(w, start, dispatch, chain):
    if dispatch in w.table_taken:
        return _valid_taken_chain(w, start, dispatch)
    equal_edge = w.table_equal.get(dispatch)
    if equal_edge is None and dispatch not in w.labels:
        return not any(c in w.labels for c in (chain[1:] if len(chain) > 1 else chain))
    if dispatch == start or len(chain) == 1 or any(c in w.labels for c in chain[:-1]):
        return False
    return all(dispatch not in _succ(p) or (dispatch not in w.byte_tables and _guarded_dispatch(w, start, p, dispatch))
               for p in w.insns.values() if p.addr not in (chain[0], equal_edge))


def _popped_constant(w, start, pop):
    """An immediate pushed before POP, possibly across stores above the pushed word."""
    p = pop
    while p.addr != start and p.addr not in w.labels:
        p = _prev(w, p.addr)
        if p is None:
            break
        if p.mn == "push" and p.ops[0][0] == "i" and p.ops[0][2] == 32:
            return p.ops[0][1]
        if p.mn in ("cmp", "test", "nop"):
            continue
        if (p.mn in ("sar", "shr", "shl", "xor", "add", "sub", "or", "and", "mov", "inc", "dec")
                and p.ops[0][0] == "r" and _reg(p.ops[0]) != 4):
            continue
        if p.mn != "mov":
            break
        d = p.ops[0]
        if d[:4] != ("m", 4, None, 1) or len(d) != 6 or not 4 <= d[4] <= 0x7fffffff:
            break
    return TOP


def const_at(w, start, at, r):
    """The constant register r holds on entry to the walked instruction at `at` on every path from start, else None."""
    state, work = {start: TOP}, [start]
    while work:
        p = w.insns.get(work.pop())
        if p is None:
            continue
        e = _effect(p, r)
        if p.mn == "pop" and p.ops[0] == ("r", r, 32) and r != 4:
            e = _popped_constant(w, start, p)
        out = state[p.addr] if e == KEEP else e
        for t in _succ(p):
            if t not in w.insns:
                continue
            new = out if t not in state or state[t] == out else TOP
            if state.get(t) != new:
                state[t] = new
                work.append(t)
    v = state.get(at)
    return v if isinstance(v, int) and not isinstance(v, bool) else None


def resolve(ws, w, ins, pend, lo, hi, start):
    """Targets of a table deferred by _table with its bound in a register, once the walk has the paths into it."""
    _, cmp_at, r, branch, chain, bytes_at = pend
    k = const_at(w, start, cmp_at, r)
    return None if k is None else _targets(ws, w, ins, lo, hi, k + (1 if branch == "ja" else 0), chain, bytes_at)


def preceding(w, ins, limit=8):
    """Contiguous predecessor stream. Used for recognition only."""
    chain = []
    while len(chain) < limit:
        ins = _prev(w, ins.addr)
        if not ins:
            break
        chain.append(ins)
    return chain
