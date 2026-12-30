"""Vectors for one function: inputs, the reference's run of the original words, the wire text and the comparison."""
from dataclasses import dataclass, field

from targets.ps2_ee.eeref.cpu import CPU
from targets.ps2_ee.eeref.memory import Fault, Memory, mix
from targets.ps2_ee.ee_steer import Steering, origin_value, set_origin, sign

RETURN, STACK, HEAP = 0x01fffff0, 0x01f00000, 0x01000000
STEPS, REPAIRS = 6000, 32
ALL_STEPS = 1500000      # of one function's runs together
M32, M64 = 0xffffffff, (1 << 64) - 1
# A callee may change these: a value the caller did not keep or load again must not survive a call.
SPOILT, SPOIL, SPOIL_F = (*range(1, 16), 24, 25), 0x9e3779b97f4a7c15, 0x00155555


def spoilt(v):
    return ((v >> 64) + SPOIL & M64) << 64 | v + SPOIL & M64
FIELDS = ["fault", "pc", *[f"r{i}{half}" for i in range(32) for half in ("", " upper")], "lo", "lo1", "hi", "hi1", "sa",
          *[f"f{i}" for i in range(32)], "acc", "fcr31", "Status",
          *[f"vf{i} {half}" for i in range(33) for half in ("xy", "zw")], *[f"vi{i}" for i in range(16)],
          "Q", "I", "R", "VU status", "MAC", "clip"]


def ordinary(x):
    """A float a game would hold: zero, one, or a value from about 1/500 to 1000."""
    kind = x & 15
    if kind < 2:
        return (0, 0x3f800000)[kind]
    return (x >> 8 & 0x807fffff) | (118 + (x >> 40) % 19) << 23


def whole(x):
    kind, x = x & 7, x >> 8
    return (x % 8, x % 8, x % 100, 0, 1, -(x % 50), sign(x), x % 5000)[kind] & M64


@dataclass
class Vector:
    seed: int
    gp: int = 0
    r: list = field(default_factory=list)
    f: list = field(default_factory=list)
    vf: list = field(default_factory=list)       # 32 is the accumulator
    vi: list = field(default_factory=list)
    mem: dict = field(default_factory=dict)
    results: dict = field(default_factory=dict)  # changed call results, by call number
    heap: int = 0
    vary: bool = False            # half the program's own data words are made up too

    def __post_init__(self):
        x = [mix(self.seed, i) for i in range(400)]
        self.vary = x[399] & 3 == 0
        self.r = [0] + [x[i] | x[i+32] << 64 for i in range(1, 32)]
        for i in range(4, 12):
            pointer = x[i] >> 60 < 11 - (i - 4)
            self.put(i, self.fresh() if pointer else whole(x[i+64]))
        self.put(28, sign(self.gp))
        self.put(29, STACK)
        self.put(30, self.fresh())
        self.put(31, RETURN)
        self.f = [ordinary(v) for v in x[100:132]]
        self.vf = [0x3f800000 << 96] + [sum(ordinary(v) << 32*k for k, v in enumerate(x[140+4*i:144+4*i]))
                                        for i in range(32)]
        self.vi = [0] + [v & 0xffff for v in x[280:295]]
        self.lo, self.hi = x[300] | x[301] << 64, x[302] | x[303] << 64
        self.sa, self.acc, self.fcr31 = x[304] & 15, ordinary(x[305]), 0x01000001 | (x[306] & 1) << 23
        self.status = 0x70030c11 ^ (x[307] & 3 == 0) << 16
        self.q, self.i = ordinary(x[308]), ordinary(x[309])
        self.rnd = 0x3f800000 | x[310] & 0x7fffff
        self.vstatus, self.mac, self.clip = x[311] & 0xfff, x[312] & 0xffff, x[313] & 0xffffff

    def put(self, i, value):
        self.r[i] = self.r[i] >> 64 << 64 | value & M64

    def fresh(self):
        self.heap += 1
        return HEAP + self.heap*0x2000 + (mix(self.seed, 5000 + self.heap) & 0xf0)

    def result(self, k):
        """The k-th callee's v0 and f0."""
        x = mix(self.seed, 6000 + k)
        value = self.results.get(k)
        if value is None:
            value = HEAP + 0x800000 + (k & 255)*0x1000 if x & 3 == 0 else whole(x >> 4)
        return value, ordinary(mix(self.seed, 90000 + k))

    def cpu(self, image, start, end):
        c = CPU(Memory(image, self.seed, (start, end), self.mem, self.vary), start)
        c.r, c.f, c.vf, c.vi = list(self.r), list(self.f), self.vf[:32], list(self.vi)
        c.vacc, c.lo, c.hi, c.sa, c.acc = self.vf[32], self.lo, self.hi, self.sa, self.acc
        c.fcr31, c.status, c.q, c.i, c.rnd = self.fcr31, self.status, self.q, self.i, self.rnd
        c.vstatus, c.mac, c.clip = self.vstatus, self.mac, self.clip
        c.source = [(("reg", i) if i not in (0, 28, 29, 31) else None, None) for i in range(33)]
        c.fsource = [("float", i) for i in range(32)]
        return c

    def wire(self, start, end, run):
        def halves(v):
            return v & M64, v >> 64
        out = [start, end]
        for v in self.r[1:]:
            out += halves(v)
        out += [*halves(self.lo), *halves(self.hi), self.sa, *self.f, self.acc, self.fcr31, self.status]
        for v in self.vf[1:]:
            out += halves(v)
        out += [*self.vi[1:], self.q, self.i, self.rnd, self.vstatus, self.mac, self.clip, len(run.calls)]
        for v, f in run.calls:
            out += [v & M64, f]
        reads = run.cpu.memory.device_reads
        out.append(len(reads))
        for v in reads:
            out += halves(v)
        initial = run.cpu.memory.initial
        out.append(len(initial))
        for a, v in initial.items():
            out += [a, v]
        return " ".join(f"{v:x}" for v in out)


class Run:
    """The original words from entry to return. Callees are recorded, not run."""

    def __init__(self, vector, image, start, end):
        self.vector, self.start, self.end = vector, start, end
        self.calls, self.visited, self.steps = [], set(), 0
        self.cpu = vector.cpu(image, start, end)

    def call(self, target):
        c = self.cpu
        c.memory.trace += [2, target, *[v & M64 for v in c.r[4:12]], *c.f[12:20], c.r[29] & M64]
        k = len(self.calls)
        value, f = self.vector.result(k)
        self.calls.append((value, f))
        for i in SPOILT:
            c.r[i] = spoilt(c.r[i])
            c.source[i] = (None, None)
        for i in range(1, 20):
            c.f[i] = c.f[i] + SPOIL_F & M32
        c.fsource[:20] = [None]*20
        c.lo, c.hi, c.sa, c.acc = spoilt(c.lo), spoilt(c.hi), c.sa + 4 & 15, c.acc + SPOIL_F & M32
        c.vacc = spoilt(c.vacc)
        c.vf[1:] = [spoilt(v) for v in c.vf[1:]]
        c.vi[1:] = [v + 0x155 & 0xffff for v in c.vi[1:]]
        c.set(2, value)
        c.f[0] = f
        c.source[2] = (("call", k), None)

    def go(self):
        c = self.cpu
        for self.steps in range(STEPS):
            site = c.pc
            if not self.start <= site < self.end:
                self.call(site)            # flow that leaves the function: a tail call
                c.pc = c.r[31] & M32
                if c.pc != RETURN:
                    raise Fault("returns elsewhere")
                return self
            self.visited.add(site)
            word = c.memory.image.word(site)
            register_jump, jump_source = word & 0xfc00003f == 8, word >> 21 & 31
            taken = c.step()
            if taken and taken[1]:
                self.call(taken[0])
                c.pc = self.site + 8
            elif taken and self.register_jump:
                if c.pc == RETURN:
                    return self
                if not self.start <= c.pc < self.end and self.jump_source == 31:
                    raise Fault("returns elsewhere")
            self.site, self.register_jump, self.jump_source = site, register_jump, jump_source
        raise Fault("too many steps")

    def expectation(self):
        c = self.cpu
        out = [0, c.pc]
        for v in c.r:
            out += [v & M64, v >> 64]
        out += [c.lo & M64, c.lo >> 64, c.hi & M64, c.hi >> 64, c.sa, *c.f, c.acc, c.fcr31, c.status]
        for v in [*c.vf, c.vacc]:
            out += [v & M64, v >> 64]
        out += [*c.vi, c.q, c.i, c.rnd, c.vstatus, c.mac, c.clip]
        return (" ".join(f"{v:x}" for v in out) + "".join(f" {a:x}={v:x}" for a, v in sorted(c.memory.writes.items()))
                + " |" + "".join(f" {v:x}" for v in c.memory.trace))


def repair(vector, run, tried):
    """Change the input a bad address came from: a pointer to a fresh object (or to null, to end a list), an index to a
    small number. The vector is then run again from its entry."""
    pointer, index = run.cpu.source[run.cpu.base]
    count = len(tried)
    for origin, is_pointer in ((pointer, True), (index, False)):
        if origin is None:
            continue
        before = tried.get(origin)
        if is_pointer and (before is None or before == 0) and not HEAP <= origin_value(vector, run, origin) < STACK:
            end_list = before is None and count > 5 and mix(vector.seed, 7000 + count) & 1
            value = 0 if end_list else vector.fresh()
        elif not is_pointer and before is None:
            value = mix(vector.seed, 8000 + count) % 4
        else:
            continue
        tried[origin] = value
        set_origin(vector, origin, value)
        return True
    if index is None and pointer is not None and tried.get(pointer) is None:
        tried[pointer] = value = vector.fresh()
        set_origin(vector, pointer, value)
        return True
    return False


def attempt(vector, image, start, end):
    """(run or None, why not, instructions run)."""
    tried, why, steps = {}, None, 0
    for _ in range(REPAIRS):
        run = Run(vector, image, start, end)
        try:
            return run.go(), None, steps + run.steps
        except Fault as fault:
            why, steps = fault.why, steps + run.steps
            if why == "too many steps" and "vary" not in tried:
                tried["vary"] = vector.vary = not vector.vary    # a wait for data another thread writes
            elif fault.address is None or not repair(vector, run, tried):
                break
    return None, why, steps


def enough(count, blocks):
    """Vectors for a function: `count`, or more when it has many blocks to reach."""
    return max(count, min(600, 2*blocks))


def suite(image, start, end, seed, count, gp=0):
    """(up to count [inputs, expected] rows, visited addresses, why the others were dropped). The first ones are made up
    (half of them, at most 48), the rest steered to comparisons that have not yet gone each way; made up again when there is nothing to steer."""
    rows, visited, why, spent, steering = [], set(), {}, 0, Steering(seed)
    for i in range(count*4):
        vector = steering.next() if len(rows) >= min(48, (count + 1)//2) and i < 2*count and 2*spent < ALL_STEPS else None
        vector = vector or Vector(seed + i, gp)
        run, reason, steps = attempt(vector, image, start, end)
        spent += steps
        if run is None:
            why[reason] = why.get(reason, 0) + 1
            if i >= 15 and not rows or spent > ALL_STEPS:
                break
            continue
        rows.append([vector.wire(start, end, run), run.expectation()])
        visited |= run.visited
        steering.learn(vector, run)
        if len(rows) == count:
            break
    return rows, visited, why


def find_gp(image):
    """The small-data pointer the program's entry code sets, or 0: a constant built with lui and addiu, then moved."""
    value = {}
    for pc in range(image.entry, image.entry + 0x400, 4):
        try:
            w = image.word(pc)
        except ValueError:
            break
        op, s, t, imm = w >> 26, w >> 21 & 31, w >> 16 & 31, (w & 0x7fff) - (w & 0x8000)
        if op == 15:
            value[t] = w << 16 & M32
        elif op == 9 and s in value:
            value[t] = value[s] + imm & M32
        elif op == 0 and w & 0x7ff in (0x21, 0x25, 0x2d) and 0 in (s, t) and s | t in value:
            value[w >> 11 & 31] = value[s | t]
        if 28 in value and op != 15:
            return value[28]
    return 0


def difference(want, got):
    if want == got:
        return None

    def parts(line):
        data, trace = line.split("|")
        data = data.split()
        if len(data) < len(FIELDS):
            raise ValueError("short result")
        return data[:len(FIELDS)], set(data[len(FIELDS):]), trace.split()
    a, w, t = parts(want)
    b, x, u = parts(got)
    for name, p, q in zip(FIELDS, a, b):
        if p != q:
            return f"{name} expected {p}, got {q}"
    if w != x:
        return f"memory differs: expected {sorted(w - x)[:3]}, got {sorted(x - w)[:3]}"
    if t != u:
        return "calls or device accesses differ"
    return None
