"""A second bounds proof for a jump table, by following every path back from the jump (Workspace.wide only: the original
Xbox walk keeps the pattern proofs of jtable.py and dispatch.py, whose results must not move).

From the jump back over every predecessor, the operand that holds the index is followed through copies and one byte table
until something bounds it: an unsigned compare with a constant on the edge taken, an equality with one, `and` with a
constant, or a constant put there. All paths must be bounded and agree on the byte table; reaching the function's start
unbounded, or an instruction that may change the operand in another way, is no proof. A byte loaded into a low register
(`xor edx, edx; mov dl, [eax+T]`) also needs the rest of the register cleared on every path before it. A path that comes
back to a state already met only repeats it. walk() asks again when the whole body is walked.
Nearest existing: jtable._table and dispatch.edge_table - straight-line patterns that stop at instructions they do not list.
"""
from . import decode_x87, lift_sse
from .jtable import SAFE, _effect, _prev, _succ, _targets, const_at

KEEPS_FLAGS = (set(SAFE) | set(decode_x87.MNEMONICS) | set(lift_sse.HANDLERS)) | {"movs"}
KEEPS_FLAGS -= {"fcomi", "fcmov", "comiss", "ucomiss", "comisd", "ucomisd"}
READS = ("cmp", "test", "push", "call", "jmp", "fld", "fild", "fcom", "ficom", "fldcw")
STATES = 4000


def _same(o, track):
    return o[:len(track)] == track and len(o) == len(track)


def _may_write(p, track):
    if track[0] == "r":
        # F3 on scalar SSE is a mandatory prefix, not a string repeat.
        # Only a GPR destination can clobber an integer selector.
        if p.mn in lift_sse.HANDLERS:
            return p.ops[0] == track
        return _effect(p, track[1]) != "keep"
    if not p.mn or p.mn in ("pushad", "popad", "pushseg", "popseg", "setseg"):
        return True
    base, index = track[1], track[2]
    if any(r is not None and _effect(p, r) != "keep" for r in (base, index)):
        return True
    if 4 in (base, index) and (p.mn in ("push", "pop", "pushseg", "popseg", "call", "leave", "enter", "pushfd", "popfd") or any(
            isinstance(o, tuple) and o[:2] == ("r", 4) for o in p.ops[:1]) and p.mn not in READS):
        return True
    if p.mn in ("push", "pushseg", "call", "enter", "pushfd", "movs", "stos", "bts", "btr", "btc"):
        return True
    for o in p.ops:
        if isinstance(o, tuple) and o[0] == "m" and p.mn not in READS and o is p.ops[0]:
            # Displacements are modulo 2**32. A store at -1 can overlap [base].
            apart = (o[1:4] == track[1:4] and len(o) == len(track) == 6
                     and ((track[4] - o[4]) & 0xffffffff) >= o[5] // 8
                     and ((o[4] - track[4]) & 0xffffffff) >= track[5] // 8)
            if not apart:
                return True
    return False


def _saved_compare(w, start, cmp, slot):
    """The checked dword was also spilled before CMP. Walk straight back
    to its exact store with no possible clobber of either copy."""
    reg = cmp.ops[0]
    if slot[0] != "m" or slot[5] != 32 or reg[0] != "r" or reg[2] != 32 or reg[1] == 4:
        return False
    p = cmp
    for _ in range(16):
        if p.addr == start or p.addr in w.labels:
            return False
        p = _prev(w, p.addr)
        if not p or p.mn not in ("mov", "lea", "nop"):
            return False
        if p.mn == "mov" and p.ops == (slot, reg):
            return True
        if _may_write(p, slot) or _may_write(p, reg):
            return False
    return False


def _edge_bound(w, start, p, to, track):
    """The entries the branch p lets track reach on its edge to `to`, or None."""
    if not p.ops or not isinstance(p.ops[0], tuple) or p.ops[0][0] != "j" or p.addr + p.size == p.ops[0][1]:
        return None
    taken = p.ops[0][1] == to
    add = {"ja": 1, "jae": 0, "jne": 1}.get(p.mn) if not taken else {"jbe": 1, "jb": 0, "je": 1}.get(p.mn)
    if add is None:
        return None
    a = p
    for _ in range(32):
        if a.addr in w.labels or a.addr == start:
            return None
        a = _prev(w, a.addr)
        if a is None:
            return None
        if a.mn == "cmp":
            break
        if (a.mn == "mov" and track[0] == "r" and a.ops[0] == track
                and a.ops[1][0] == "r" and a.ops[1][2] == 32 and a.ops[1][1] != 4):
            track = a.ops[1]
            continue
        if not a.mn or (a.mn not in KEEPS_FLAGS and not (a.mn[0] == "j" and a.mn != "jmp")) or _may_write(a, track):
            return None
    if a.mn != "cmp" or not (_same(a.ops[0], track) or _saved_compare(w, start, a, track)):
        return None
    k = a.ops[1]
    v = k[1] if k[0] == "i" else const_at(w, start, a.addr, k[1]) if k[0] == "r" and k[2] == 32 else None
    if v is None and k[0] == "r" and k[2] == 32 and k[1] != 4:
        v = _equal_constant(w, start, a, k)
    return None if v is None else v + add


def _equal_constant(w, start, p, reg):
    """An earlier cmp reg,K / jne establishes K on its fallthrough alone."""
    for _ in range(16):
        if p.addr == start or p.addr in w.labels:
            return None
        p = _prev(w, p.addr)
        if p is None:
            return None
        if p.mn == "jne" and p.ops[0][1] != p.addr + p.size:
            if p.addr == start or p.addr in w.labels:
                return None
            cmp = _prev(w, p.addr)
            if cmp and cmp.mn == "cmp" and cmp.ops[0] == reg and cmp.ops[1][0] == "i":
                return cmp.ops[1][1]
            return None
        if p.mn not in ("mov", "sub", "cmp", "jg", "je") or _may_write(p, reg):
            return None
    return None


def _spilled(w, start, ins):
    """VC: cmp/ja, zero a stack dword, copy one map byte into it,
    reload and dispatch. Match every instruction including the fallthrough
    edge so neither the stack address nor the bounded selector can change."""
    p, chain = ins, []
    for _ in range(6):
        if p.addr == start or p.addr in w.labels:
            return None
        p = _prev(w, p.addr)
        if p is None:
            return None
        chain.append(p)
    return spill_bound(ins.ops[0], chain)


def spill_bound(op, chain):
    """Selector and map for a validated six-instruction fallthrough, newest first."""
    reload, store, load, clear, guard, cmp = chain
    if [i.mn for i in chain] != ["mov", "mov", "mov", "mov", "ja", "cmp"]:
        return None
    idx, slot = reload.ops
    byte, source = load.ops
    if (len(op) != 6 or idx != ("r", op[2], 32) or idx[1] == 4
            or len(slot) != 6 or slot[:4] != ("m", 4, None, 1) or slot[5] != 32
            or clear.ops != (slot, ("i", 0, 32)) or store.ops != (slot[:5] + (8,), byte)
            or byte[0] != "r" or byte[1] >= 4 or byte[2] != 8
            or len(source) != 6 or source[0] != "m" or source[1] in (None, 4)
            or source[2] is not None or source[5] != 8
            or cmp.ops[0] != ("r", source[1], 32) or cmp.ops[1][0] != "i"
            or guard.ops[0][1] == clear.addr):
        return None
    return cmp.ops[1][1] + 1, source[4]


def _biased(w, start, ins):
    """lea tmp,[base-K]; cmp tmp,N; ja default; movzx idx,[base+T].
    On the fallthrough base == tmp+K modulo 2**32, so the map begins at T+K."""
    chain = []
    p = ins
    for _ in range(4):
        if p.addr == start or p.addr in w.labels:
            return None
        p = _prev(w, p.addr)
        if p is None:
            return None
        chain.append(p)
    return biased_bound(ins.ops[0], chain)


def biased_bound(op, chain):
    """Selector and map for a validated four-instruction fallthrough, newest first."""
    load, guard, cmp, lea = chain
    if (load.mn, guard.mn, cmp.mn, lea.mn) != ("movzx", "ja", "cmp", "lea"):
        return None
    tmp, source = lea.ops
    idx, mem = load.ops
    if (idx != ("r", op[2], 32) or tmp[2] != 32 or cmp.ops[0] != tmp or cmp.ops[1][0] != "i"
            or len(source) != 6 or source[1] is None or source[1] == tmp[1] or source[2] is not None
            or len(mem) != 6 or mem[:4] != source[:4] or mem[5] != 8):
        return None
    return cmp.ops[1][1] + 1, (mem[4] - source[4]) & 0xffffffff


def _repeated_bias(w, start, ins):
    """Two identical LEAs compute the same normalized index, even if it wraps.
    The unsigned guard checks that exact result before the map read."""
    p, seq = ins, []
    for _ in range(6):
        if p.addr == start or p.addr in w.labels:
            return None
        p = _prev(w, p.addr)
        if not p:
            return None
        seq.append(p)
    if [p.mn for p in seq] != ["mov", "xor", "lea", "ja", "cmp", "lea"]:
        return None
    load, clear, second, guard, check, first = seq
    idx = ins.ops[0][2]
    reg = ("r", idx, 32)
    byte, mem = load.ops
    dst, src = second.ops
    if (idx >= 4 or byte != ("r", idx, 8) or clear.ops != (reg, reg)
            or dst[2] != 32 or dst[1] == idx or len(mem) != 6 or mem[5] != 8
            or mem[:4] != ("m", dst[1], None, 1) or src != first.ops[1]
            or first.ops[0][2] != 32 or first.ops[0][1] in src[1:3]
            or check.ops[0] != first.ops[0] or check.ops[1][0] != "i"
            or guard.ops[0][1] == second.addr):
        return None
    return check.ops[1][1] + 1, mem[4]


def _remainder(w, start, branch, track):
    """VC unsigned division by 12 followed by a counted subtraction loop.
    For uint32 n, n*0xaaaaaaab/2**35 = n/12 + n/(3*2**35). Error < 1/24,
    so truncation gives exactly floor(n/12). The guard excludes zero trips."""
    if track[0] != "r" or track[1] in (0, 2, 4) or branch.addr in w.labels:
        return None
    head = branch.ops[0][1]
    if head >= branch.addr or head <= start <= branch.addr:
        return None
    count = _prev(w, branch.addr)
    if not count or count.mn != "sub" or count.ops[1] != ("i", 1, 32):
        return None
    slot = count.ops[0]
    if len(slot) != 6 or slot[:4] != ("m", 4, None, 1) or slot[5] != 32:
        return None
    step = _prev(w, count.addr)
    if not step or step.mn != "sub" or step.ops != (track, ("i", 12, 32)):
        return None
    # One loop entrance and one back edge. No other stores, implicit writes,
    # stack movement, or control flow between initialization and decrement.
    if any(head < a <= branch.addr for a in w.labels):
        return None
    incoming = [p for p in w.insns.values() if head in _succ(p)]
    if len(incoming) != 2 or branch not in incoming or _prev(w, head) not in incoming:
        return None
    a = head
    while a < step.addr:
        p = w.insns.get(a)
        if (not p or p.mn not in ("mov", "movzx", "lea", "add", "sub", "xor", "shr", "shl")
                or p.ops[0][0] != "r" or _may_write(p, track) or _may_write(p, ("r", 4, 32))):
            return None
        a += p.size
    if a != step.addr:
        return None
    p = _prev(w, head)
    if p and p.mn == "mov" and p.ops[0] == p.ops[1] and p.ops[0][0] == "r" and p.addr not in w.labels and p.addr != start:
        p = _prev(w, p.addr)
    for mn, ops in (("mov", (slot, ("r", 2, 32))), ("shr", (("r", 2, 32), ("i", 3, 8))),
                    ("mul", (track,)), ("mov", (("r", 0, 32), ("i", 0xaaaaaaab, 32)))):
        if not p or p.mn != mn or p.ops != ops or p.addr in w.labels or p.addr == start:
            return None
        p = _prev(w, p.addr)
    if p and p.mn == "jb" and p.ops[0][1] == branch.addr + branch.size and _edge_bound(w, start, p, p.ops[0][1], track) == 12:
        return 12
    return None


def _step(w, start, p, to, state):
    """(bound, None), (None, next state) or None (no proof) for the state at `to` seen from its predecessor p."""
    track, table, zero = state
    if zero is not None and track != ("r", zero, 32):
        e = _effect(p, zero)
        if e == 0:
            zero = None
            if track is None:
                return 0, None
        elif e != "keep":
            return None
    if track is None:
        return None, (None, table, zero)
    n = _edge_bound(w, start, p, to, track)
    if n is None and p.mn == "mov" and p.ops[0] == track and p.ops[1][0] == "i":
        n = p.ops[1][1] + 1
    if n is None and p.mn == "jne" and p.addr + p.size == to:
        n = _remainder(w, start, p, track)
    if n is None and p.mn == "and" and p.ops[0] == track and p.ops[1][0] == "i":
        n = p.ops[1][1] + 1
    if n is None and p.mn == "and" and p.ops[0] == track and track[0] == "r" and p.ops[1][0] == "r":
        # The destination can hold the mask before AND reg,variable.
        mask = const_at(w, start, p.addr, track[1])
        if mask is not None:
            n = mask + 1
    if n is None and track[0] == "r":
        e = _effect(p, track[1])
        n = e + 1 if isinstance(e, int) and not isinstance(e, bool) else None
    if n is not None:
        return n, (None, table, zero) if zero is not None else None
    if p.mn in ("mov", "movzx") and p.ops[0][0] == "r" and track[0] == "r" and p.ops[0][1] == track[1]:
        d, s = p.ops[0], p.ops[1]
        byte = s[0] == "m" and s[5] == 8 and s[1] is not None and s[2] is None and len(s) == 6 and table is None
        if byte and (d == track or (p.mn == "mov" and d[2] == 8 and d[1] < 4 and s[1] != d[1])):
            return None, (("r", s[1], 32), s[4], None if d == track else d[1])
        if p.mn == "mov" and d == track and (s[0] == "r" or s[0] == "m" and s[5] == 32 and len(s) == 6):
            return None, (s, table, zero)
        return None
    return None if _may_write(p, track) else (None, state[:2] + (zero,))


def table(ws, w, start, ins, lo, hi):
    """The targets of the table jump ins, or None."""
    if len(ins.ops[0]) != 6:
        return None
    from .narrow import narrow
    from .jtable import preceding
    chain = preceding(w, ins, 4)
    if proof := narrow(ins.ops[0], chain):
        entries = {start, *w.labels, *getattr(getattr(w, "seh", None), "roles", ())}
        if all(i.addr not in entries for i in [ins, *chain[:proof[1]-1]]):
            return _targets(ws, w, ins, lo, hi, proof[0], [], None)
    remap = _biased(w, start, ins) or _spilled(w, start, ins) or _repeated_bias(w, start, ins)
    if remap:
        return _targets(ws, w, ins, lo, hi, remap[0], [], remap[1])
    before = {}
    for p in w.insns.values():
        for t in _succ(p):
            before.setdefault(t, []).append(p)
    first = (("r", ins.ops[0][2], 32), None, None)
    seen, work, bounds, tables = {(ins.addr, first)}, [(ins.addr, first)], [], set()
    while work:
        a, state = work.pop()
        if a == start or not before.get(a) or len(seen) > STATES or a in getattr(getattr(w, "seh", None), "roles", ()):
            return None
        for p in before.get(a, ()):
            got = _step(w, start, p, a, state)
            if got is None:
                return None
            n, nxt = got
            if n is not None and state[0] is not None:
                bounds.append(n)
                tables.add(state[1])
            if nxt is not None and (p.addr, nxt) not in seen:
                seen.add((p.addr, nxt))
                work.append((p.addr, nxt))
    if not bounds or len(tables) != 1:
        return None
    return _targets(ws, w, ins, lo, hi, max(bounds), [], tables.pop())


def guarded_bound(op, chain):
    """Local unsigned checks in reverse program order. Return slot count,
    length of the proof (including its anchor), and spill if validation
    still needs a non-local producer. The caller checks incoming edges."""
    if len(op) != 6 or op[0] != "m" or not chain:
        return None
    scaled = op[1] is not None and op[2] is None and op[3] == 1
    if not scaled and (op[1] is not None or op[2] is None or op[3] != 4):
        return None
    track = ("r", op[1] if scaled else op[2], 32)
    if track[1] == 4:
        return None
    from .narrow import cached
    if live := cached(op, chain):
        return live
    p, spill, k = chain[0], None, 0
    if scaled:
        if p.mn == "shl" and p.ops == (track, ("i", 2, 8)):
            k = 1
            if len(chain) > k and chain[k].mn == "mov" and chain[k].ops[0] == track:
                track = chain[k].ops[1]
                if track[0] != "r" or track[1] == 4:
                    return None
                k += 1
        elif (p.mn == "mov" and p.ops[0] == track and p.ops[1][:4] == ("m", 4, None, 1)
              and len(p.ops[1]) == 6):
            spill, k = p.ops[1], 1
        else:
            return None
    elif p.mn == "and" and p.ops[0] == track and p.ops[1][0] == "i":
        bits = {255: 8, 65535: 16}.get(p.ops[1][1])
        if not bits or bits == 8 and track[1] >= 4:
            return None
        track, k = ("r", track[1], bits), 1
    if len(chain) < k + 2:
        return None
    branch, cmp = chain[k:k+2]
    if (branch.mn not in ("ja", "jae") or cmp.mn != "cmp" or cmp.ops[1][0] != "i"
            or branch.ops[0][1] == branch.addr + branch.size):
        return None
    n = cmp.ops[1][1] + int(branch.mn == "ja")
    if not 0 < n <= 1024:
        return None
    if spill:
        return n, k+2, spill
    if k:
        return (n, k+2, None) if cmp.ops[0] == track else None
    # MOV index,source before CMP source,N. Neither register may change.
    source = cmp.ops[0]
    if source == track or source[0] != "r" or source[2] != 32 or source[1] == 4:
        return None
    for j, i in enumerate(chain[2:8], 3):
        if i.mn == "mov" and i.ops == (track, source):
            return n, j, None
        if (i.mn not in ("nop", "xor", "mov") or _may_write(i, track) or _may_write(i, source)):
            break
    return None
