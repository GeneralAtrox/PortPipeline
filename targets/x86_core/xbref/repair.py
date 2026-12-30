"""The slice judge's vectors, second stage: inputs repaired by finding out what the bad address depends on.

vectors.repair changes an input only when the faulting register still holds a plain copy of it. This stage starts where that
gives up, on vectors of its own after the first stage's, and learns the rest by experiment on the ORIGINAL code:
- a known pointer with a far field (a game's one big object: Black & White 1 reads 2 MB into it, 2 reads 5 MB) goes to the
  big-object region (place.BIG_AT), which every executor fills alike; a "base" that is really an index into an image table
  becomes a small index;
- a computed address: each input the run read last is changed a little and the run repeated. The address moved by the same
  amount: that input is the pointer. By another amount: it is an index. It is then set to a usable value;
- a loop that does not end: the comparisons of its last steps name the inputs it waits for (a count, a list's next pointer, a
  callee's result, the end of a range), and one is set to a small number, zero, the other operand's value or a few strides from the
  other end, whichever ends the run. A loop that is only long gets the reference's own limits (LONG);
- a divide fault: the divisor becomes small and not zero, or the high half of the dividend zero.
Nothing here decides a verdict: a vector counts only if the unchanged rules find the finished run valid, and every executor then
runs the same written inputs. The work is bounded by steps per set (BUDGET).
"""
import collections
import random

from . import machine
from .machine import M32, Fault

BUDGET, ROUNDS, TRIALS, WINDOW, SALT = 2000000, 40, 12, 600, 0x52455343
LONG = "long"  # not a change: the run is valid with the reference's own step limit
LIMITS = ("step limit", "call limit")
COMPARES = ("cmp", "test", "and", "or", "sub", "dec")


class _Watch(set):
    """Machine.hit of a trace: run() adds each address just before it executes it."""

    def __init__(self, m):
        set.__init__(self)
        self.m = m

    def add(self, pc):
        set.add(self, pc)
        if self.m.steps > self.m.since:
            self.m.look(pc)


class Trace(machine.Machine):
    """A machine that remembers what it read from its inputs (log) and what its last steps compared (seen)."""
    since = 1 << 30

    def reset(self, v):
        machine.Machine.reset(self, v)
        self.log, self.seen, self.quiet, self.hit, self.offs = {}, {}, False, _Watch(self), {}

    def load(self, a, n):
        x = machine.Machine.load(self, a, n)
        if not self.quiet and not any(a + i in self.wset for i in range(n)):
            self.log.pop((a, n), None)
            self.log[a, n] = x
        return x

    def mock(self, target, table, key):
        self.quiet = True
        try:
            return machine.Machine.mock(self, target, table, key)
        finally:
            self.quiet = False

    def look(self, pc):
        ins = self.fn.insns.get(pc)
        if ins is None or ins.mn not in COMPARES:
            return
        self.ins, self.quiet = ins, True
        try:
            vals = [self.get(o) if o[0] in "rmi" else None for o in ins.ops[:2]]
            for k, o in enumerate(ins.ops[:2]):
                if o[0] not in "rm" or vals[k] is None:
                    continue
                g = self.org32(o)
                if g:
                    self.near(pc, k, g, vals, ins.ops)
                    self.seen.setdefault((g[0], "small"), None)
                    self.seen.setdefault((g[0], "zero"), None)
                other = vals[1 - k] if len(vals) > 1 else None
                for kind, x in (("equal", other), ("nought", 0 if not g or g[1] else None)):
                    mut = self.mutation(o, x) if x is not None else None
                    if mut:
                        self.seen.setdefault((mut[0], kind), mut[1])
        except Fault:
            pass  # the comparison itself faults: the run says so when it gets there
        finally:
            self.quiet = False

    def near(self, pc, k, g, vals, ops):
        """A compared value that moves by the same stride each round: its loop ends after NEAR strides when the other operand
        is that far from the start, or the start that near the other operand."""
        was = self.offs.get((pc, k))
        self.offs[pc, k] = g
        if was is None or was[0] != g[0] or was[1] == g[1] or len(vals) < 2 or vals[1 - k] is None:
            return
        by = g[1] - was[1]
        by = by - (1 << 32) if by >= 1 << 31 else by + (1 << 32) if by < -(1 << 31) else by
        off = g[1] - (1 << 32) if g[1] >= 1 << 31 else g[1]
        first = (off % abs(by)) if by > 0 else -(-off % abs(by))
        end = first + NEAR * by  # from the input's own value
        mut = self.mutation(ops[1 - k], vals[k] - off + end & M32)
        if mut:
            self.seen.setdefault((mut[0], "near"), mut[1])
        self.seen.setdefault((g[0], "near"), vals[1 - k] - end & M32)


NEAR = 2


def pointer(r):
    return machine.SCR_BASE + 0x1000 + 4 * r.randrange(0x1000)


def big_pointer(r):
    return machine.BIG_BASE + 0x1000 + 4 * r.randrange(0x400)


def place_pointer(r, off):
    """A pointer whose field at off lies in the test memory, or None."""
    off -= (off >> 31) << 32
    if -0x1000 <= off <= 0x8000:
        return pointer(r)
    return big_pointer(r) if 0 < off <= machine.BIG_SIZE - 0x10000 else None


class Aid:
    """The second stage's state for one set of one function: its own random stream, its step budget, what helped before."""

    def __init__(self, m, fn, seed, apply, operands):
        self.r, self.left, self.long = random.Random(seed ^ SALT), BUDGET, False
        self.good = fn.__dict__.setdefault("good", collections.Counter())  # shared by the function's sets
        self.t, self.apply, self.operands = Trace(m.img, m.base, m.mem0, m.readonly), apply, operands
        self.fixed = []  # the changes made to the vector in hand

    def run(self, fn, v, limit, mut=None, since=1 << 30):
        """The Fault of v (with mut applied) in the trace machine, or None for a valid run."""
        t = self.t
        t.since, was, t.call_limit = since, t.spent, machine.CALL_MAX if limit == machine.STEP_LIMIT else machine.FIRST_CALL_LIMIT
        if mut:
            v = v.copy()
            self.apply(v, mut)
        try:
            t.run(fn, v, limit)
            return None
        except Fault as f:
            return f
        finally:
            self.left -= t.spent - was

    def fix(self, m, fn, v, f, seen, limit):
        """The (slot, value) that takes the run past f, LONG, or None."""
        if self.left <= 0:
            return None
        if f.why in LIMITS:
            return self.loop(m, fn, v, f, seen, limit)
        if f.why.startswith("divide fault"):
            d = m.ins.ops[0]
            zero = m.get(d) == 0
            mut = m.mutation(d, self.r.randrange(1, 9)) if zero else m.mutation(("r", 2, 32), 0)
            return mut or self.shake(m, fn, v, limit)
        if f.kind not in ("read", "write") or f.addr is None:
            return None
        return self.far(m, f, seen) or self.probe(m, fn, v, f, seen, limit)

    def far(self, m, f, seen):
        for o in self.operands(m.ins):
            base = o[1]
            g = m.org[base] if base is not None and base != 4 else None
            if g is None or (f.addr - m.ea(o)) & M32 >= 64 or seen["far", g[0]] >= 2:
                continue
            rest = (m.ea(o) - m.r[base]) & M32
            if 0 <= rest - m.base < len(m.img):
                x = 4 * self.r.randrange(8)
            else:
                x = place_pointer(self.r, rest)
            if x is not None:
                seen["far", g[0]] += 1
                return g[0], (x - g[1]) & M32
        return None

    def inputs(self, fn, v):
        """The inputs the traced run read, the latest first: [(slot, value, bytes)]."""
        t, out = self.t, []
        for (a, n), x in reversed(t.log.items()):
            if a - n < machine.ENTRY_ESP < a + 4 or fn.addr <= a < (fn.end or fn.addr + 1):
                continue  # the return address, or the function's own constants
            out.append((("m", a, n), x, n))
            if len(out) == TRIALS:
                break
        ks = dict.fromkeys((c + i) % 8 for c in range(len(t.calls) - 1, max(-1, len(t.calls) - 3), -1) for i in range(3))
        return out + [(("k", k), v.rets[k], 4) for k in ks] + [(("r", i), v.regs[i], 4) for i in range(7)]

    def probe(self, m, fn, v, f, seen, limit):
        at, steps = m.ins.addr, m.steps
        self.run(fn, v, limit)
        first = None
        for slot, x, n in self.inputs(fn, v):
            if self.left <= 0:
                break
            if seen["probe", slot] >= 3:
                continue
            step = 8 if n == 4 else 1
            g = self.run(fn, v, limit, (slot, x + step & (1 << 8 * n) - 1))
            if g is None or g.kind != f.kind or g.addr is None or g.addr == f.addr or self.t.steps != steps or self.t.ins.addr != at:
                continue
            if (g.addr - f.addr) & M32 != step or n < 4:  # an index: small, unless it is already
                if x >= 0x100 or seen["probe", slot] == 0:
                    seen["probe", slot] += 1
                    return slot, self.r.randrange(4)
            elif first is None:
                first = slot, x
        if first is None:
            return self.shake(m, fn, v, limit)
        slot, x = first
        seen["probe", slot] += 1
        p = place_pointer(self.r, (f.addr - x) & M32)
        return slot, (p if p is not None else x + pointer(self.r) - f.addr) & M32

    def shake(self, m, fn, v, limit):
        """No input moves the address or divisor evenly: the first one that, set to a plain value, takes the run further."""
        steps = m.steps
        self.run(fn, v, limit)
        for slot, x, n in self.inputs(fn, v)[:TRIALS // 2]:
            for val in (self.r.randrange(1, 9), 0, pointer(self.r)):
                if self.left <= 0 or n < 4 and val > 0xFF:
                    break
                g = self.run(fn, v, limit, (slot, val))
                if g is None or self.t.steps > steps and g.why not in LIMITS:
                    return slot, val
        return None

    def loop(self, m, fn, v, f, seen, limit):
        self.run(fn, v, limit, since=max(0, m.steps - WINDOW))
        at = {"small": lambda: self.r.randrange(1, 5), "zero": lambda: 0}
        tries = sorted(self.t.seen.items(), key=lambda kv: -self.good[kv[0][0][0], kv[0][1]])  # stable: loop order within a kind
        for (slot, kind), x in tries[:2 * TRIALS]:
            if self.left <= 0:
                break
            mut = slot, at[kind]() if kind in at else x
            g = self.run(fn, v, limit, mut)
            if g is None or g.why not in LIMITS:
                self.good[slot[0], kind] += 1
                return mut
        if limit < machine.STEP_LIMIT and self.left > machine.STEP_LIMIT:
            g = self.run(fn, v, machine.STEP_LIMIT)
            if g is None or g.why not in LIMITS:
                self.long = True
                return LONG
        return None
