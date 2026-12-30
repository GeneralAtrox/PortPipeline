"""Where a run's values came from, and what it compared: used to repair and to steer made-up inputs, never for answers."""
from .mmi import M32, M64, sg


class Watch:
    def watch(self):
        self.source = [(None, None)]*33  # where a register's pointer and its index came from
        self.scale = [0]*33              # how far a register was shifted right since its input
        self.fsource = [None]*32
        self.stored = {}
        self.base = 0                    # the base register of the access now running
        self.tests = {}                  # (pc, which side was larger): the first such comparison there

    def follow(self, d, s, t=0):
        """d holds a sum of s and t: remember which input was the pointer and which the index."""
        (p, i), (q, j) = self.source[s], self.source[t]
        if p and q:
            if self.r[t] & M32 >= 0x100000 > self.r[s] & M32:
                p, q = q, p
            i = i or q
        self.source[d] = (p or q, i or j)

    def load_source(self, t, a, size):
        if t:
            self.source[t] = self.stored.get(a, (("memory", a, min(size, 4)), None))

    def save_source(self, t, a, size):
        if size >= 4:
            self.stored[a] = self.source[t]

    def compare(self, a, b, s, t, unsigned=False, cases=0):
        """Registers s and t (0: a constant) hold a and b. `cases`: b is a constant that may limit a jump table."""
        if not unsigned:
            a, b = sg(a, 64), sg(b, 64)
        self.tests.setdefault((self.pc, (a > b) - (a < b)),
                              (a, b, (self.source[s], self.scale[s]), (self.source[t], self.scale[t]), cases))
        if a < b == cases:
            self.tests.setdefault((self.pc, "case", a), None)

    def compare_floats(self, order, a, b, s, t):
        side = (order(a) > order(b)) - (order(a) < order(b))
        self.tests.setdefault((self.pc, side), (a, b, ((self.fsource[s],), 0), ((self.fsource[t],), 0), 0))
