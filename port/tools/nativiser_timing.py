"""Deadline-bounded timing transforms on target-supplied straight-line CFGs.

Nearest existing: nativiser_wait.py - reasons about RAM polls in C but has
no instruction costs, hardware observation deadlines or control barriers.

The target proves operand invariance and supplies costs including the taken
latch. A guarded access is pure only on the successful side of its guard.
All offsets are relative to entry, never to an absolute host time.
"""
from dataclasses import dataclass
from enum import IntEnum
from typing import Callable, Hashable


class Effect(IntEnum):
    PURE = 0
    TIME_OBS = 1
    TIME_STALL = 2
    SCHED_SYNC = 3


PURE, TIME_OBS, TIME_STALL, SCHED_SYNC = Effect


@dataclass(frozen=True)
class TimingOp:
    clocks: int
    effect: Effect = PURE
    maximum: int | None = None
    address: int | None = None
    width: int = 0
    store: bool = False
    guarded: bool = False
    invariant: bool = False
    idempotent: bool = False
    reads: frozenset = frozenset()
    writes: frozenset = frozenset()
    control: str = ""
    target: Hashable | None = None

    def __post_init__(self):
        if self.clocks < 0 or self.bound < self.clocks:
            raise ValueError("invalid clock range")

    @property
    def bound(self):
        return self.clocks if self.maximum is None else self.maximum


@dataclass(frozen=True)
class ConsoleTimingSpec:
    cycle_var: str
    event_var: str
    step_var: str
    pure_ram: Callable[[int, int], bool]
    pure_rom: Callable[[int, int], bool]
    classify_op: Callable[[TimingOp], Effect]
    poll_deadline_fn: Callable[[int, int, int], str | None]

    def effect(self, op):
        kind = max(op.effect, self.classify_op(op))
        if kind == PURE and op.width and op.address is not None:
            if not (self.pure_ram(op.address, op.width) or
                    (not op.store and self.pure_rom(op.address, op.width))):
                return SCHED_SYNC
        return kind

    def slice_expr(self, cost, deadline=None):
        if cost <= 0:
            raise ValueError("a repeated pass must make progress")
        # The signed distance handles a wrapping 32-bit clock. Targets
        # schedule the next event less than half a clock domain ahead.
        delta = f"({deadline or self.event_var} - {self.cycle_var})"
        return f"((int){delta} > 0 ? ({delta} - 1u) / {cost}u : 0u)"

    def commit(self, count, cost, steps):
        return (f"{self.cycle_var} += ({count}) * {cost}u; "
                f"{self.step_var} += ({count}) * {steps}u;")


@dataclass(frozen=True)
class TimingCFG:
    blocks: dict[Hashable, tuple[TimingOp, ...]]


@dataclass(frozen=True)
class Charge:
    offset: int
    flush: bool
    check: bool
    exit: bool
    cold: bool


def coalesce_ebb(spec, ops, inline_mem=True):
    """Fold only inside a guarded single-entry region. The emitter commits
    the last offset on exit and rematerializes cold offsets before the bus.
    A dynamic cost must be committed separately at its instruction.
    """
    pending = 0
    result = []
    for op in ops:
        pending += op.clocks
        kind = spec.effect(op)
        cold = bool(inline_mem and op.guarded and op.width and not op.control)
        flush = (kind != PURE and not cold) or op.bound != op.clocks or bool(op.control)
        result.append(Charge(pending, flush, kind >= TIME_STALL,
                             kind == SCHED_SYNC and not cold, cold))
        if flush:
            pending = 0
    return tuple(result)


@dataclass(frozen=True)
class Slice:
    clocks: int
    steps: int
    limit: str

    def passes(self, now, deadline, trip=None):
        distance = (deadline - now) & 0xffffffff
        n = (distance - 1) // self.clocks if 0 < distance < 0x80000000 else 0
        return n if trip is None else min(n, trip)


def _loop(ops, key, kind):
    return (ops and ops[-1].control == kind and ops[-1].target == key and
            all(not op.control for op in ops[:-1]) and
            all(op.bound == op.clocks for op in ops) and sum(op.clocks for op in ops) > 0)


def hoist_counted_loops(spec, cfg):
    """Only the taken iterations. The real latch executes the expiry pass.
    Guarded streams need a preheader range proof for the entire slice.
    """
    result = {}
    for key, ops in cfg.blocks.items():
        if not _loop(ops, key, "count") or ops[-1].width or ops[-1].store:
            continue
        counter = ops[-1].writes
        if not counter or any((op.reads | op.writes) & counter for op in ops[:-1]):
            continue
        if any(spec.effect(o) != PURE and not (o.guarded and o.width and o.invariant)
               for o in ops):
            continue
        cost = sum(o.clocks for o in ops)
        result[key] = Slice(cost, len(ops), spec.slice_expr(cost))
    return result


@dataclass(frozen=True)
class Leaf:
    clocks: int
    steps: int


def summarize_leaf_cycles(spec, cfg):
    """Summarize direct callees with one path and a guarded return stack.
    Acyclic tails can share a summary. Cycles and nested calls are refused.
    """
    known = {}
    for head in {op.target for ops in cfg.blocks.values() for op in ops if op.control == "call"}:
        path = []
        tail = None
        seen = set()
        key = head
        while key in cfg.blocks and key not in seen:
            if key in known:
                tail = known[key]
                break
            seen.add(key)
            ops = cfg.blocks[key]
            if not ops or any(o.control for o in ops[:-1]):
                break
            end = ops[-1]
            if any(spec.effect(o) != PURE or o.clocks != o.bound for o in ops[:-1]):
                break
            if end.clocks != end.bound:
                break
            if end.control == "return" and (end.guarded or spec.effect(end) == PURE):
                tail = Leaf(end.clocks, 1)
                path.append((key, ops[:-1]))
                break
            if end.control != "jump" or spec.effect(end) != PURE:
                break
            path.append((key, ops))
            key = end.target
        if tail is None:
            continue
        for label, body in reversed(path):
            tail = Leaf(tail.clocks + sum(o.clocks for o in body), tail.steps + len(body))
            known[label] = tail
    return known


def collapse_poll_loops(spec, cfg):
    """Run pass one normally. A deadline is measured from that actual read,
    so a transition between the read and the latch forbids skipping.
    """
    result = {}
    for key, ops in cfg.blocks.items():
        if not _loop(ops, key, "poll") or ops[-1].width or ops[-1].writes:
            continue
        changed, live_in, tainted = set(), set(), set()
        elapsed = 0
        deadlines = [spec.event_var]
        for op in ops:
            elapsed += op.clocks
            kind = spec.effect(op)
            if op.store or kind > TIME_OBS or (kind == TIME_OBS and not op.width):
                break
            if op.width:
                if not op.invariant or op.address is None:
                    break
                if kind == TIME_OBS:
                    if not op.idempotent:
                        break
                    deadline = spec.poll_deadline_fn(op.address, op.width, elapsed)
                    if deadline is None:
                        break
                    deadlines.append(deadline)
            live_in.update(op.reads - changed)
            depends = bool(op.width or op.reads & tainted)
            changed.update(op.writes)
            tainted.difference_update(op.writes)
            if depends:
                tainted.update(op.writes)
        else:
            if live_in & changed or not (ops[-1].reads & tainted):
                continue
            # Take the earliest limit by comparing pass counts, not unsigned
            # timestamps that may straddle rollover.
            limits = [spec.slice_expr(elapsed, d) for d in deadlines]
            limit = limits[0]
            for other in limits[1:]:
                limit = f"({limit} < {other} ? {limit} : {other})"
            result[key] = Slice(elapsed, len(ops), limit)
    return result
