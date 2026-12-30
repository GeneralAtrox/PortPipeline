"""The slice judge's vectors, second stage (repair.py has its repairs): starts of its own for a set the first stage left short
or, when it dropped starts, with instructions no vector ran; then the edge search from what was kept.

A set that was short keeps every valid start until it holds n; one that was not keeps only vectors that reach something new.
Where starts are hard to make valid, more are varied from one that is: about half of the inputs its repair did not set are
drawn again, small numbers it set too. A varied vector counts only when its run read other input values than every vector of this
stage before it, so the number of valid vectors is never raised by copies. A start whose run would change a guessed x87
result depth is dropped once anything is kept, as in vectors.draw_more. The stage stops when HOPELESS starts give nothing.
"""
import collections

from . import machine, repair, vectors

HOPELESS, LONG_SET, SPENT = 24, 20, 1500000  # LONG_SET: enough valid vectors for a function whose loops are long


def vary(r, v, fixed):
    """A copy of v with about half of its free inputs drawn again."""
    w = v.copy()
    held = {slot for slot, _ in fixed}
    at = machine.ENTRY_ESP + 4
    for vals, kinds, slot in ((w.regs, "PPPPSSSRRE", lambda i: ("r", i)), (w.rets, "PPSRE", lambda i: ("k", i)),
                              (w.stack, "PPPPSSSRREF", lambda i: ("m", at + 4 * i))):
        for i in range(len(vals)):
            s = slot(i)
            if r.random() < 0.5 and s not in held and (s[0] != "m" or not any(s[1] + b in w.pokes for b in range(4))):
                vals[i] = vectors._value(r, r.choice(kinds))
    for i in range(len(w.xmm or ())):
        if r.random() < 0.5 and ("x", i) not in held:
            w.xmm[i] = vectors._value(r, "F")
    last = dict(fixed)
    for slot, x in last.items():
        if 0 < x < 16 and r.random() < 0.5:
            vectors.apply(w, (slot, r.randrange(1, 9)))
    return w


def short_loop(aid, fn, v):
    """Pair early guard arguments with usable buffers. The end of a
    timed-out loop may no longer read the selector that chose its size."""
    t, start = aid.t, machine.ENTRY_ESP + 4
    seen, paired = collections.Counter(), set()
    for _ in range(5):
        fault = aid.run(fn, v, 64, since=0)
        if not fault:
            return bool(paired)
        # Try matching a cursor or a small end marker in scratch memory.
        # Replay after changing a cursor before considering another loop.
        mut = next(((slot, val) for (slot, kind), val in t.seen.items()
                    if kind == "equal" and slot[0] == "m" and slot not in paired
                    and (len(slot) == 2 or slot[2] == 4)
                    and val is not None and (0 <= val - machine.SCR_BASE < machine.SCR_SIZE or 0 < val <= 255)
                    and 0 <= slot[1] - machine.SCR_BASE <= machine.SCR_SIZE - 4
                    and t.log.get((slot[1], 4)) != val), None)
        if mut:
            paired.add(mut[0])
        elif fault.kind in ("read", "write"):
            mut = vectors.repair(t, fault, aid.r, seen)
        if not mut:
            break
        vectors.apply(v, mut)
    if paired:
        return True
    guards = {slot[1] for slot, kind in t.seen if slot[0] == "m" and kind in ("zero", "nought")
              and start <= slot[1] < start + 64}
    if not guards:
        return False
    for (a, size) in t.log:
        if size == 4 and start <= a <= start + 60 and not (a - start) % 4 and a not in guards:
            v.stack[(a - start)//4] = repair.pointer(aid.r)
    for a in guards:
        v.stack[(a - start)//4] = 0
    return True


def stage(m, fn, seed, n, kept, covered, reached, stats, xmm, fp):
    aid, had = repair.Aid(m, fn, seed, vectors.apply, vectors.mem_operands), len(kept)
    queue, tried, runs, m.spent = collections.deque(), collections.Counter(), 0, 0
    parents, reads, copies0 = [], set(), stats["varied copies dropped"]

    def read_key(v):
        """What the run of v read from its inputs: memory and stack words, scripted results."""
        if aid.run(fn, v, machine.STEP_LIMIT) is not None:
            return None
        t = aid.t
        return hash((tuple(sorted(t.log.items())), tuple(v.rets[:min(len(t.calls) + 2, 8)]) if t.calls else ()))

    def consider(v, depth, varied=False):
        fd, fg = dict(fn.fdelta), fn.fguess
        aid.fixed = []
        ok = vectors.attempt(m, fn, v, aid.r, stats, aid)
        if kept and (fn.fdelta != fd or fn.fguess != fg):
            fn.fdelta, fn.fguess = fd, fg
            return False
        if not ok:
            return False
        fresh = m.goals - covered or not m.hit <= reached
        if fresh or not depth and len(kept) < n:
            edges, key = m.sugg, read_key(v)
            if varied and (key is None or key in reads):
                stats["varied copies dropped"] += 1
                return False
            reads.add(key)
            covered.update(m.goals)
            reached.update(m.hit)
            kept.append(v)
            stats["second stage kept"] += 1
            queue.extend((v, k, mut, depth + 1) for k, mut in edges)
        return ok

    short = had < n
    starts, good, plain = iter(vectors.base_vectors(seed ^ repair.SALT, 3 * n if short else vectors.NVEC, xmm, fp)), 0, 0
    calls = collections.Counter(i.ops[0] for i in fn.insns.values() if i.mn == "call")
    repeated = any(count >= 2 for count in calls.values())
    for i in range(4 * n if short else vectors.NVEC):
        if aid.long:
            m.call_limit, n = machine.CALL_MAX, min(n, LONG_SET)
        if short and len(kept) >= n or i >= HOPELESS and not parents or m.spent > SPENT:
            break
        copies = stats["varied copies dropped"] - copies0
        varied = short and parents and i >= HOPELESS // 2 and 2 * good < plain and (copies < 8 + 2 * len(reads) or i % 4 == 0)
        if varied:
            v, fixed = aid.r.choice(parents)
            v = vary(aid.r, v, fixed)
            stats["varied starts"] += 1
        else:
            v, fixed = next(starts, None), []
            if v is None:
                break
            if short and i % 2 == 0 and aid.left >= 320:
                stats["guard and pointer starts"] += short_loop(aid, fn, v)
            stats["second-stage starts"] += 1
            plain += 1
        if short and repeated and i % 4 == 1:
            # Repeated calls can supply matching coordinates or bounds.
            # Also vary both halves together on a copy of a valid start.
            v.rets[2:4] = v.rets[:2]
        if consider(v, 0, varied):
            good += not varied
            if len(parents) < 24:
                parents.append((v, fixed + aid.fixed))
    top = len(kept) + vectors.MAX_KEEP
    while queue and runs < vectors.MAX_RUNS and len(kept) < top and m.spent < 2 * SPENT and not aid.long:
        v, key, mut, depth = queue.popleft()
        if key in covered or tried[key] >= 6 or depth > vectors.MAX_DEPTH:
            continue
        tried[key] += 1
        runs += 1
        w = v.copy()
        vectors.apply(w, mut)
        consider(w, depth)
