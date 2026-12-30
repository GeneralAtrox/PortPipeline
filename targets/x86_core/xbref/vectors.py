"""The slice judge's vectors: the starting mix, pointer repair, and edge-value vectors, chosen by running the
ORIGINAL code in xbref. The idea is the Dreamcast judge's (TcRepair, TcBoundPass); the x86 side is written fresh.

Starting mix: n vectors per function (xb_prepare passes config.json's vectors_dev, 48 per set, as on the other
consoles; 12, NVEC, for a caller that names none), seeded by its address: each register, stack word and scripted result is a
pointer into the scratch region, a small number, a random word, an edge value or a float; four corner vectors.
Repair: a vector that faults on memory outside the regions is changed, not dropped. The faulting operand's base (or
index) is traced to the input it came from (Machine provenance) and that input becomes a scratch pointer (or a small
index): a register, a stack word, a scripted result, or a memory word, which is written as a poke (P line), so a
global the function reads a pointer from is set the same way (the "global hint"). Up to MAX_REPAIRS rounds.
Edges: every kept vector proposes inputs that would reach an edge no kept vector has reached (edges.py); a proposal
is kept when its run is valid and does reach a new edge. While instructions stay unreached, up to EXTRA_ROUNDS more
starting mixes are tried and kept on the same rule.
Draw until valid: when fewer than n vectors are kept after all that, more starts are drawn (draw_more) from a stream of
the same mix on another seed, each repaired the same way and kept only if valid, until n are kept or DRAW_CAP_X x n
starts are drawn in all (576 for 48), stopping early when the valid rate so far cannot reach a third of n by the cap.
Second stage (rescue.py): a set still short of n, or one that dropped starts and has not run every instruction, gets
starts of its own whose repair also finds computed pointers, far fields and the inputs a loop waits for; they come last.
The drawn ones come after everything the first draw keeps, so the first draw's vectors stay a prefix of the set. Every executor (the C runner, Ghidra, xbref) then runs the
same written vectors: choosing them decides nothing about a verdict.
"""
import collections
import random
import re
import struct

from . import fpu, ops_avx, ops_bits, ops_int, ops_mmx, ops_more, ops_now, ops_simd, ops_sse, x87  # noqa: F401  (register the handlers)
from . import machine
from . import repair as second
from .machine import M32, SCR_SIZE, STK_SIZE, Fault, Vec

PTR_N = 0x1000  # pointers are the scratch base + 0x1000 + 4k: 4 KB below and 44 KB above stay in the region
EDGES = (0, 1, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0xFF, 0x100, 0xFFFF, 0x10000, 0x7F, 0x80, 0x8000)
FLOATS = struct.unpack("<24I", struct.pack("<24f", 0.0, -0.0, 1.0, -1.0, 0.5, 2.0, 3.0, 100.0, 1e-3, 1e10, -7.25,
                                           65536.0, 2147483648.0, 4294967296.0, -2147483904.0, 0.1, 255.5, 1e-40,
                                           -0.75, 1.5, 16777216.0, 16777217.0, 3.4e38, -1e-20))
NVEC, FBITS = 12, (0, 2, 4, 6, 7, 11)
MAX_REPAIRS, GEN_STEPS, MAX_RUNS, MAX_KEEP, STEP_BUDGET, MAX_DEPTH, EXTRA_ROUNDS = 12, 4000, 260, 48, 500000, 4, 3
# draw until valid (measured 2026-12-20 on 320 short sets of four games: 16 valid reached by 576 starts in 86%, by 192 in
# 61%; 48 valid in 60% and 18%; sets with no valid start in the first 48 almost never reach 16, hence the early stop)
DRAW_CAP_X, DRAW_SALT = 12, 0x44524157
OLD_LIMIT = 20000  # steps a run may take when no start ended within GEN_STEPS


def _pointer(r):
    return machine.SCR_BASE + 0x1000 + 4 * r.randrange(PTR_N)


def _value(r, kind):
    if kind == "P":
        return _pointer(r)
    if kind == "S":
        return r.randrange(16)
    if kind == "F":
        return r.choice(FLOATS)
    return r.choice(EDGES) if kind == "E" else r.getrandbits(32)


def mem_image(platform=None):
    r = random.Random(0x5842)
    words = [_value(r, r.choice("PPPPPPPSSSSSRRRRRREFFF")) for _ in range(SCR_SIZE // 4)]
    if platform == "win32_x86":
        # Keep the TEB, 64 TLS slots and distinct 16-byte blocks below the pointer pool.
        base = machine.SCR_BASE
        words[0x818 // 4] = base + 0x800
        words[0x82C // 4] = base + 0x900
        for i in range(64):
            words[0x900 // 4 + i] = base + 0xA00 + 16 * i
    stack = [0xA5000000 | 4 * i for i in range(STK_SIZE // 4)]  # painted: a stale stack word is recognisable
    return struct.pack("<%dI" % (len(words) + len(stack)), *words, *stack)


def base_vectors(seed, n=NVEC, xmm=False, fp=False):
    r = random.Random(seed)
    out = []
    for i in range(n):
        reg_k = {0: "P", 1: "S", 2: "P", 3: "S"}.get(i)
        stk_k = {0: "P", 1: "S", 2: "S", 3: "P"}.get(i)
        regs = [_value(r, reg_k or r.choice("PPPPSSSRRE")) for _ in range(7)]
        flags = sum((r.getrandbits(1)) << b for b in FBITS)
        stack = [_value(r, stk_k or r.choice("PPPPSSSRREF")) for _ in range(16)]
        rets = [_value(r, r.choice("PPSRE")) for _ in range(8)]
        out.append(Vec(regs, flags, stack, rets))
    if xmm:
        rx = random.Random(seed ^ 0x584D4D)
        for v in out:
            v.xmm = [_value(rx, rx.choice("FFFFFFFR")) for _ in range(32)]
    for i, v in enumerate(out if fp else ()):  # an x87 function: a control word per vector, an empty stack
        v.fpu = [fpu.CWS[i % len(fpu.CWS)], []]
    return out


def apply(v, mut):
    slot, value = mut
    if slot[0] == "r":
        v.regs[slot[1]] = value
    elif slot[0] == "k":
        v.rets[slot[1]] = value
    elif slot[0] == "x":
        v.xmm[slot[1]] = value
    else:
        for i in range(slot[2] if len(slot) > 2 else 4):
            v.pokes[slot[1] + i] = value >> (8 * i) & 0xFF


def mem_operands(ins):
    if ins.mn in ("movs", "cmps"):
        return [("m", 6, None, 1, 0, 32), ("m", 7, None, 1, 0, 32)]
    if ins.mn in ("stos", "scas"):
        return [("m", 7, None, 1, 0, 32)]
    if ins.mn == "lods":
        return [("m", 6, None, 1, 0, 32)]
    return [o for o in ins.ops if isinstance(o, tuple) and o[0] == "m"]


def repair(m, f, r, seen):
    """The input change that moves the faulting access into the scratch region, or None."""
    if f.kind is None or f.addr is None:
        return None
    for o in mem_operands(m.ins):
        base, index = o[1], o[2]
        ea = m.ea(o)
        if (f.addr - ea) & M32 >= 64:
            continue
        rest = (ea - (m.r[base] if base is not None else 0)) & M32
        rest -= (rest >> 31) << 32
        g = m.org[base] if base is not None and base != 4 else None
        gi = m.org[index] if index is not None else None
        if g and -0x1000 <= rest <= 0x8000 and seen[g[0]] < 3:
            seen[g[0]] += 1
            return g[0], (_pointer(r) - g[1]) & M32
        if gi and seen[gi[0]] < 2:
            seen[gi[0]] += 1
            return gi[0], (r.randrange(4) - gi[1]) & M32
    return None


def norm(why):
    return re.sub(r" at [0-9a-f]{8}", "", why)


def attempt(m, fn, v, r, stats, aid=None):
    """Run v, repairing it in place; True when the run is valid (m then holds its goals and proposals). aid: the second
    stage's repairs too (repair.Aid)."""
    seen, limit = collections.Counter(), machine.STEP_LIMIT if aid and aid.long else GEN_STEPS
    m.probe = not aid  # edges are looked for once the run is valid: the last run again
    for _ in range((second.ROUNDS if aid else MAX_REPAIRS) + 1):
        try:
            m.run(fn, v, limit)
            if aid and not m.probe:
                m.probe = True
                continue
            return True
        except Fault as f:
            if f.kind == "fstack" and v.fpu is not None:  # an x87 value the function expects: from a callee, or at entry
                if m.fcall is not None:
                    fn.fdelta[m.fcall], fn.fguess = 1, True
                    stats["float results guessed"] += 1
                    continue
                if not m.calls and len(v.fpu[1]) < 8:
                    v.fpu[1].append(x87.from_ieee(r.choice(FLOATS), x87.F32)[0])
                    stats["x87 entry values added"] += 1
                    continue
            mut = repair(m, f, r, seen)
            if f.kind == "fcw" and seen["fcw"] < 3:  # a control word read from an input: give it a usable one
                seen["fcw"] += 1
                mut = m.mutation(m.ins.ops[0], r.choice(fpu.CWS))
            if mut is None and aid:
                mut = aid.fix(m, fn, v, f, seen, limit)
                if mut is second.LONG:
                    limit, m.call_limit = machine.STEP_LIMIT, machine.CALL_MAX
                    continue
                stats["second-stage repairs"] += mut is not None
            if mut is None:
                stats["why: " + norm(f.why)] += 1
                return False
            apply(v, mut)
            if aid:
                aid.fixed.append(mut)
                m.probe = False
            stats["repairs"] += 1
    stats["why: repair rounds used up"] += 1
    return False


def draw_more(m, fn, seed, r, n, kept, stats, xmm, fp):
    """More starts until n vectors are kept or DRAW_CAP_X x n starts are drawn in all; appended after the first draw's.
    A start whose run would change a guessed x87 result depth is not kept and the guess is undone, so every vector
    kept before stays valid as it was. After every n starts, the draw stops when the valid rate so far
    cannot bring the set to a third of n by the cap (stats "draws stopped early")."""
    cap = DRAW_CAP_X * n - n
    got = 0
    for i, v in enumerate(base_vectors(seed ^ DRAW_SALT, cap, xmm, fp) if len(kept) < n else ()):
        if len(kept) >= n:
            break
        if i and i % n == 0 and len(kept) + got * (cap - i) / i < n // 3:
            stats["draws stopped early"] += 1
            break
        fd, fg = dict(fn.fdelta), fn.fguess
        stats["starts"] += 1
        ok = attempt(m, fn, v, r, stats)
        if fn.fdelta != fd or fn.fguess != fg:
            fn.fdelta, fn.fguess = fd, fg
            if ok:
                stats["why: needs a new x87 result guess (a later draw)"] += 1
            continue
        if ok:
            kept.append(v)
            got += 1
            stats["base"] += 1
            stats["drawn valid"] += 1
    if len(kept) < n:
        stats["short at the cap" if got or len(kept) else "none valid"] += 1


def generate(m, fn, seed, pool=False, xmm=False, fp=False, n=NVEC):
    """(vectors, stats) for one function. pool: keep every valid candidate and try more (the planted-fault check's
    "could any vector see it" measure), instead of only those that reach a new edge. n: the starting mix's size; its
    first NVEC vectors are the 12-vector mix's (same seed, same draw order), and the run, keep and step budgets grow by
    what the larger mix spends, so the edge search after it gets the room it had at 12."""
    r = random.Random(seed ^ 0x9E3779B9)
    covered, kept, tried, stats = set(), [], collections.Counter(), collections.Counter()
    queue, reached = collections.deque(), set()
    n = max(int(n), NVEC)
    grow = n - NVEC
    max_runs, max_keep = (600 + grow, 240 + grow) if pool else (MAX_RUNS + grow, MAX_KEEP + grow)
    budget = STEP_BUDGET + grow * GEN_STEPS
    m.probe, m.covered, m.spent, fn.guess = True, covered, 0, True
    m.big, m.call_limit = False, machine.FIRST_CALL_LIMIT

    def consider(v, depth):
        stats["runs"] += 1
        if not attempt(m, fn, v, r, stats):
            return
        new = m.goals - covered
        if depth and not new and not pool:
            return
        covered.update(m.goals)
        reached.update(m.hit)
        kept.append(v)
        stats["base" if not depth else "edge"] += 1
        for key, mut in m.sugg:
            queue.append((v, key, mut, depth + 1))

    base = base_vectors(seed, n + (48 if pool else 0), xmm, fp)
    for v in base:
        consider(v, 0)
    for extra in range(EXTRA_ROUNDS + 1):
        while queue and stats["runs"] < max_runs and len(kept) < max_keep and m.spent < budget:
            v, key, mut, depth = queue.popleft()
            if (key in covered and not pool) or tried[key] >= 6 or depth > MAX_DEPTH:
                continue
            tried[key] += 1
            w = v.copy()
            apply(w, mut)
            consider(w, depth)
        if len(reached) == len(fn.insns) or extra == EXTRA_ROUNDS or stats["runs"] >= max_runs or pool:
            break
        for v in base_vectors(seed + 0x51ED0000 * (extra + 1), NVEC, xmm, fp):
            consider(v, 1)
    stats["starts"] = len(base)
    if not pool:
        draw_more(m, fn, seed, r, n, kept, stats, xmm, fp)
        if not kept and stats["why: step limit"]:
            for v in base[:n]:  # long loops: a start is good when it ends within the old limit of the executors
                try:
                    m.run(fn, v, OLD_LIMIT)
                    kept.append(v)
                    reached.update(m.hit)
                except Fault:
                    if len(kept) < 1 and v is base[min(7, n - 1)]:
                        break
        if len(kept) < n or len(reached) < len(fn.insns) and any(k.startswith("why: ") for k in stats):
            m.big = True
            rescue.stage(m, fn, seed, n, kept, covered, reached, stats, xmm, fp)
    m.probe, m.big, m.call_limit, fn.guess = False, True, machine.CALL_MAX, False
    if fn.fguess:  # a float result was guessed after some vectors were kept: keep those still valid with it
        ok = []
        for v in kept:
            try:
                m.run(fn, v)
                ok.append(v)
            except Fault:
                stats["dropped after a float-result guess"] += 1
        kept = ok
    stats["goals"] = len(covered)
    if not kept:  # nothing valid: the starting vectors go to the answer key anyway, which says why
        kept = base[:n]
    for v in kept:
        assert all(not machine.ENTRY_ESP <= a < machine.ENTRY_ESP + 4 for a in v.pokes), "a poke on the return address"
    return kept, stats


from . import rescue  # noqa: E402  (it needs this module's starts and repair)
