"""Compare checkpoint replays, rank divergent code and fields, and test a writer intervention.

Nearest existing: tools/oracle_probe.py - does not pair input branches or replay a candidate store.
Run causal_probe.py --help for the supplied experiment. Other platforms implement
ProbeAdapter, returning guest addresses and instruction PCs (not host pointers).
"""
from collections import Counter, defaultdict
from dataclasses import dataclass, field
from typing import Protocol, Sequence


@dataclass(frozen=True, slots=True)
class Store:
    pc: int
    address: int
    size: int
    value: int
    caller: int | None = None  # innermost observed call target, when known


@dataclass
class Frame:
    ram: bytes
    rgb: bytes
    pcs: Counter = field(default_factory=Counter)
    calls: Counter = field(default_factory=Counter)
    writes: list[Store] = field(default_factory=list)


@dataclass
class Trace:
    frames: list[Frame]  # index 0 is the checkpoint, before the first input
    hits: int = 0


@dataclass(frozen=True)
class Override:
    tick: int  # one based
    store: Store
    value: int


class ProbeAdapter(Protocol):
    base: int
    endian: str
    width: int
    height: int
    neutral: int

    def run(self, checkpoint: bytes, inputs: Sequence[int], patch: Override | None = None) -> Trace:
        """Restore checkpoint, then replay. Match patch by tick, PC, address, size and old value once."""
        ...


@dataclass(frozen=True, order=True)
class Field:
    address: int
    size: int

    def series(self, adapter, trace, signed=False):
        offset = self.address - adapter.base
        if offset < 0 or offset + self.size > len(trace.frames[0].ram):
            raise ValueError("field outside captured RAM")
        return [int.from_bytes(f.ram[offset:offset+self.size], adapter.endian, signed=signed)
                for f in trace.frames]

    def describe(self):
        # Width is observed. Signedness is ambiguous for positive samples.
        return dict(address=hex(self.address), interpretations=[f"{s}{8*self.size}" for s in "ui"])


def check_pair(adapter, a, b):
    if len(a.frames) != len(b.frames) or len(a.frames) < 2:
        raise ValueError("unequal or empty trace")
    if a.frames[0] != b.frames[0]:
        raise ValueError("checkpoint mismatch")
    ram_size = len(a.frames[0].ram)
    for f in a.frames + b.frames:
        if len(f.ram) != ram_size or len(f.rgb) != adapter.width * adapter.height * 3:
            raise ValueError("inconsistent capture size")


def rank(a, b, attr):
    """Frame-aligned subtraction retains shifted execution even when net counts cancel."""
    totals = [Counter(), Counter()]
    changes = {}
    for tick, (x, y) in enumerate(zip(a.frames, b.frames)):
        left, right = getattr(x, attr), getattr(y, attr)
        totals[0].update(left)
        totals[1].update(right)
        for pc in left.keys() | right.keys():
            delta = right[pc] - left[pc]
            if delta:
                row = changes.setdefault(pc, dict(pc=hex(pc), first=tick, added=0, removed=0))
                row["added" if delta > 0 else "removed"] += abs(delta)
    for pc, row in changes.items():
        row.update(control=totals[0][pc], action=totals[1][pc], exclusive=not totals[0][pc])
    return sorted(changes.values(), key=lambda r: (not r["exclusive"], not r["added"],
                                                   r["first"], -r["added"], r["pc"]))


def clusters(addresses, gap=0):
    """Inclusive ranges. A gap allows unchanged padding inside a candidate object."""
    windows = []
    for address in sorted(set(addresses)):
        if windows and address - windows[-1][1] <= gap + 1:
            windows[-1][1] = address
        else:
            windows.append([address, address])
    return windows


@dataclass
class Difference:
    first: dict
    writers: dict
    last: dict
    fields: dict
    calls: list
    pcs: list

    def export(self, gap=0):
        return dict(calls=self.calls, pcs=self.pcs,
                    windows=[[hex(a), hex(b)] for a, b in clusters(self.first, gap)],
                    bytes={hex(addr): dict(first=tick,
                        last_at_divergence={branch: hex(pcs[addr]) for branch, pcs in self.last.items()
                                            if addr in pcs}, **{
                        branch: sorted(map(hex, self.writers[branch].get(addr, ())))
                        for branch in ("control", "action")}) for addr, tick in self.first.items()},
                    fields=[dict(**f.describe(), writers=sorted(map(hex, sites)))
                            for f, sites in sorted(self.fields.items())])


def diff(adapter, control, action):
    check_pair(adapter, control, action)
    first = {}
    for tick, (a, b) in enumerate(zip(control.frames, action.frames)):
        for i, (x, y) in enumerate(zip(a.ram, b.ram)):
            if x != y:
                first.setdefault(adapter.base+i, tick)
    fields = defaultdict(set)
    writers, last = {}, {}
    for name, trace in (("control", control), ("action", action)):
        by_byte = writers[name] = defaultdict(set)
        last[name] = {}
        for tick, frame in enumerate(trace.frames):
            for w in frame.writes:
                for addr in range(w.address, w.address + w.size):
                    if addr in first:
                        by_byte[addr].add(w.pc)
                        if tick <= first[addr]:
                            last[name][addr] = w.pc
                        if name == "action" and w.size in (1, 2, 4):
                            fields[Field(w.address, w.size)].add(w.pc)
    return Difference(first, writers, last, fields, rank(control, action, "calls"), rank(control, action, "pcs"))


def motion(adapter, action, delta, radius=32):
    """Infer fixed-point pairs by exact integration, allowing either update order.

    Test half-width fractional parts and require a varying velocity, so a
    constant timer increment cannot masquerade as acceleration.
    """
    pairs = []
    values = {f: f.series(adapter, action, True) for f in delta.fields}
    for pos, xs in values.items():
        if pos.size not in (2, 4):
            continue
        steps = [b-a for a, b in zip(xs, xs[1:])]
        moving = sum(bool(d) for d in steps)
        if moving < 6:
            continue
        for vel, vs in values.items():
            if vel.size * 2 != pos.size or abs(pos.address-vel.address) > radius:
                continue
            if pos.address-vel.size < vel.address < pos.address+pos.size or len(set(vs)) < 4:
                continue
            shift = 4 * (pos.size - vel.size)
            for lag in (0, 1):
                hits = sum(d != 0 and d == v << shift for d, v in zip(steps, vs[lag:]))
                if hits >= 6 and hits >= .7 * moving:
                    pairs.append((hits, pos, vel, lag))
    return sorted(pairs, key=lambda x: (-x[0], x[1], x[2]))


@dataclass(frozen=True)
class Prediction:
    patch: Override
    observable: Field
    tick: int
    minimum: int  # signed minimum displacement in raw field units
    roi: tuple | None = None  # exclusive upper bounds, require all visual changes inside if supplied
    min_pixels: int = 1
    signed: bool = False


def verify(adapter, action, perturbed, prediction):
    """Require one matched intervention, a sustained directed effect and RGB evidence."""
    check_pair(adapter, action, perturbed)
    p, t = prediction.patch, prediction.tick
    if not 1 <= p.tick < t < len(action.frames) or not prediction.minimum or prediction.min_pixels < 1:
        raise ValueError("invalid intervention or observation")
    w = p.store
    if not 0 <= p.value < 1 << (w.size*8):
        raise ValueError("override outside store width")
    expected = Store(w.pc, w.address, w.size, p.value, w.caller)
    before = action.frames[p.tick].writes
    after = perturbed.frames[p.tick].writes
    hit = (perturbed.hits == 1 and w in before and p.value != w.value and
           after[:before.index(w)+1] == before[:before.index(w)] + [expected])
    identical = action.frames[:p.tick] == perturbed.frames[:p.tick]
    x, y = (prediction.observable.series(adapter, tr, prediction.signed) for tr in (action, perturbed))
    direction = 1 if prediction.minimum > 0 else -1
    sustained = all((y[i]-x[i])*direction >= abs(prediction.minimum) for i in (t-1, t))
    a, b = action.frames[t].rgb, perturbed.frames[t].rgb
    changed = [i//3 for i in range(0, len(a), 3) if a[i:i+3] != b[i:i+3]]
    left, top, right, bottom = prediction.roi or (0, 0, adapter.width, adapter.height)
    inside = sum(left <= i % adapter.width < right and top <= i // adapter.width < bottom
                 for i in changed)
    visual = inside == len(changed) and inside >= prediction.min_pixels
    return dict(status="verified" if hit and identical and sustained and visual else "rejected",
                matched=hit, identical_prefix=identical, sustained=sustained, visual=visual,
                pixels=len(changed), inside=inside, tick=t, minimum=prediction.minimum,
                signed=prediction.signed, roi=prediction.roi, min_pixels=prediction.min_pixels,
                observable=prediction.observable.describe(), action=x[t], perturbed=y[t],
                intervention=dict(tick=p.tick, pc=hex(w.pc), address=hex(w.address),
                                  size=w.size, original=w.value, replacement=p.value,
                                  call=hex(w.caller) if w.caller is not None else None))


def probe(adapter, checkpoint, inputs, discover):
    """Run neutral and action once. Try ranked predictions until one passes."""
    a = adapter.run(checkpoint, [adapter.neutral]*len(inputs))
    b = adapter.run(checkpoint, inputs)
    if len(a.frames) != len(inputs)+1:
        raise ValueError("incomplete replay")
    delta = diff(adapter, a, b)
    rejected = []
    for hypothesis in discover(adapter, a, b, delta):
        w = hypothesis.patch.store
        if w.pc not in delta.fields.get(Field(w.address, w.size), ()):
            raise ValueError("candidate is not a divergent action field")
        c = adapter.run(checkpoint, inputs, hypothesis.patch)
        result = verify(adapter, b, c, hypothesis)
        if result["status"] == "verified":
            return (a, b, c), delta, result, rejected
        rejected.append(result)
    return (a, b), delta, None, rejected


if __name__ == "__main__":
    from causal_probe_sonic3 import main
    main()
