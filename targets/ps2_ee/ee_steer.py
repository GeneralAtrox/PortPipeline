"""Steered inputs. Made-up numbers seldom meet the one value a branch waits for, so C that turns a branch wrongly could
pass. Each comparison the reference ran is known with the inputs its two sides came from (eeref/watch.py): those inputs
are changed so that the sides become equal, one apart either way, or each index of a jump table."""
from copy import deepcopy

from targets.ps2_ee.eeref.memory import mix

M32, M64 = 0xffffffff, (1 << 64) - 1
TRIES = 6                # for one outcome of one comparison


def sign(v):
    return (v & M32 ^ 0x80000000) - 0x80000000 & M64


def origin_value(vector, run, origin):
    kind, where, *size = origin
    if kind == "reg":
        return vector.r[where] & M32
    if kind == "float":
        return vector.f[where]
    if kind == "call":
        return run.calls[where][0] & M32
    memory = run.cpu.memory
    return int.from_bytes(bytes([memory.initial.get(where + i, memory.now.get(where + i, 0))
                                 for i in range(*size)]), "little")


def set_origin(vector, origin, value):
    kind, where, *size = origin
    if kind == "reg":
        vector.put(where, sign(value))
    elif kind == "float":
        vector.f[where] = value & M32
    elif kind == "call":
        vector.results[where] = sign(value)
    else:
        vector.mem.update(enumerate((value & (1 << 8*size[0]) - 1).to_bytes(size[0], "little"), where))


class Steering:
    def __init__(self, seed):
        self.seed, self.seen, self.tries = seed, set(), {}
        self.sides, self.cases, self.turn = [], [], 0

    def learn(self, vector, run):
        """Note what this run compared, and which inputs could turn each comparison another way."""
        tests = run.cpu.tests
        self.seen.update(tests)
        for (pc, side), (a, b, first, second, cases) in [t for t in tests.items() if t[1]]:
            for want in (0, -1, 1):
                if (pc, want) not in self.seen:
                    self.propose(self.sides, vector, run, (pc, want), first, b + want - a)
                    self.propose(self.sides, vector, run, (pc, want), second, a - want - b)
            for k in range(cases if cases <= 256 else 0):
                if (pc, "case", k) not in self.seen:
                    self.propose(self.cases, vector, run, (pc, "case", k), first, k - a)

    def propose(self, queue, vector, run, key, side, change):
        origins, scale = side
        change = change << scale if scale > 0 else change >> -scale
        for origin in origins:
            if origin:
                before = origin_value(vector, run, origin)
                for value in (before + change, before - change):     # minus: the input was negated or subtracted
                    queue.append((key, vector, origin, value))

    def next(self):
        """A changed copy of an earlier vector, or None when nothing is left to try."""
        while self.sides or self.cases:
            self.turn += 1
            queue = self.sides if self.sides and (self.turn % 3 or not self.cases) else self.cases
            pick = mix(self.seed, 40000 + self.turn) % len(queue)
            queue[pick], queue[-1] = queue[-1], queue[pick]
            key, vector, origin, value = queue.pop()
            if key in self.seen or self.tries.get(key, 0) >= TRIES:
                continue
            self.tries[key] = self.tries.get(key, 0) + 1
            changed = deepcopy(vector)
            set_origin(changed, origin, value)
            return changed
        return None
