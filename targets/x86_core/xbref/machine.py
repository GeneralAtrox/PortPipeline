"""Reference interpreter for the slice judge. Execute decoded instructions independently of the lifter.
Scratch and stack reset from mem0. Image and big-object writes use a per-vector overlay.
Mocked calls record inputs and supply scripted results. Reading an undefined flag faults.
Provenance tracks a copied input plus a constant as (slot, offset) for pointer and edge repair.
"""
import collections
import struct

from . import place as _place

SCR_SIZE, STK_SIZE, SENTINEL = 0x10000, 0x4000, 0x7FFE0000
TABLE_POKED = "the vector overwrote the function's own jump table"
STEP_LIMIT, FIRST_CALL_LIMIT, CALL_MAX = 60000, 256, 1024
BIG_SIZE = _place.BIG_SIZE
M32 = 0xFFFFFFFF
CF, PF, AF, ZF, SF, DF, OF = 1, 4, 0x10, 0x40, 0x80, 0x400, 0x800
STATUS = CF | PF | AF | ZF | SF | OF
PAR = bytes(1 - bin(i).count("1") % 2 for i in range(256))
OPS = {}
NO_PUSH_RESET = ("push", "mov", "lea", "xor", "movzx", "movsx", "nop")


def op(*names):
    def deco(f):
        for n in names:
            OPS[n] = f
        return f
    return deco


def place(base, size):
    """Set all regions before making vectors. Read addresses as machine.SCR_BASE, never by import."""
    global SCR_BASE, STK_BASE, ENTRY_ESP, BIG_BASE
    SCR_BASE = _place.scratch(base, size)
    STK_BASE = SCR_BASE + _place.STACK_AT
    ENTRY_ESP = STK_BASE + 0x3000
    BIG_BASE = SCR_BASE + _place.BIG_AT


place(0, 0)


class Fault(Exception):
    def __init__(self, why, addr=None, kind=None):
        Exception.__init__(self, why)
        self.why, self.addr, self.kind = why, addr, kind


class Vec:
    """One vector's inputs: 7 registers (eax ecx edx ebx ebp esi edi), flags, 16 stack words above the return
    address, 8 scripted results, memory pokes {address: byte}, and 32 xmm lane words (or None)."""
    __slots__ = ("regs", "flags", "stack", "rets", "pokes", "xmm", "fpu")

    def __init__(self, regs, flags, stack, rets, pokes=None, xmm=None, fpu=None):
        self.regs, self.flags, self.stack, self.rets = regs, flags, stack, rets
        self.pokes, self.xmm, self.fpu = pokes or {}, xmm, fpu  # fpu: [control word, [st0, st1...]] as raw (se, sig)

    def copy(self):
        return Vec(list(self.regs), self.flags, list(self.stack), list(self.rets), dict(self.pokes),
                   self.xmm and list(self.xmm), self.fpu and [self.fpu[0], list(self.fpu[1])])

    def lines(self, idx):
        out, ws, i = [], sorted(self.pokes), 0
        while i < len(ws):
            j = i
            while j + 1 < len(ws) and ws[j + 1] == ws[j] + 1 and j - i < 63:
                j += 1
            out.append("P %x %s" % (ws[i], bytes(self.pokes[a] for a in ws[i:j + 1]).hex()))
            i = j + 1
        if self.xmm:
            out.append("X " + " ".join("%x" % x for x in self.xmm))
        if self.fpu:
            out.append("Y " + " ".join("%x" % x for x in [self.fpu[0], *(y for r in self.fpu[1] for y in r)]))
        out.append("V " + " ".join("%x" % x for x in [idx, *self.regs, self.flags, *self.stack, *self.rets]))
        return out


class Fn:
    """What a run needs of one function: its instructions, the bytes of arguments each direct callee removes
    (purge), and the same per indirect call site (sites). guess: fill an unknown one from the run (vectors.py)."""

    def __init__(self, addr, insns, purge, sites, fdelta=None, end=None):
        self.addr, self.insns, self.purge, self.sites, self.guess = addr, insns, dict(purge), dict(sites), False
        self.fdelta, self.fguess = dict(fdelta or {}), False  # x87 depth change per ("T", callee) / ("S", site)
        self.end = end  # the next function's start: constant tables before it are this function's own (ops_int._jmp)


class _Registers(list):
    """Invalidate table provenance on every register write, including implicit writes."""
    def __setitem__(self, reg, value):
        self.own.discard(reg)
        super().__setitem__(reg, value)


class Machine:
    @classmethod
    def from_workspace(cls, ws, mem0):
        # PE IMAGE_SCN_MEM_WRITE and XBE's W flag use different bits.
        mask = 0x80000000 if ws.info.get("platform") == "win32_x86" else 1
        ro = [(s["va"], s["va"] + s["vsize"]) for s in ws.sections if not s["flags"] & mask]
        return cls(ws.buf, ws.base, mem0, ro)

    def __init__(self, img, base, mem0, readonly=()):
        self.readonly = readonly
        self.big, self.call_limit = True, CALL_MAX  # generation narrows these for the first draw
        self.img, self.base, self.mem0 = img, base, mem0
        self.probe, self.covered, self.spent = False, (), 0
        self.fs_base = SCR_BASE + 0x800  # the same in every executor

    def reset(self, v):
        self.seg = [0x23, 0x1b, 0x23, 0x23, 0x3b, 0]
        self.scr = bytearray(self.mem0[:SCR_SIZE])
        self.stk = bytearray(self.mem0[SCR_SIZE:])
        self.over, self.wset, self.shadow = {}, set(), {}
        g = v.regs
        self.r = [g[0], g[1], g[2], g[3], ENTRY_ESP, g[4], g[5], g[6]]
        self.org = [(("r", 0), 0), (("r", 1), 0), (("r", 2), 0), (("r", 3), 0), None, (("r", 4), 0), (("r", 5), 0),
                    (("r", 6), 0)]
        f = v.flags
        self.cf, self.pf, self.af, self.zf = f & 1, f >> 2 & 1, f >> 4 & 1, f >> 6 & 1
        self.sf, self.of, self.df, self.undef = f >> 7 & 1, f >> 11 & 1, 0, 0
        struct.pack_into("<17I", self.stk, ENTRY_ESP - STK_BASE, SENTINEL, *v.stack)
        self.own = set()  # registers holding a value copied from changed bytes of this function
        self.vpokes = set()
        for a, b in v.pokes.items():
            self.poke(a, b)
        self.ymm_hi = [[0]*4 for _ in range(8)]
        self.xmm = [list(v.xmm[4 * i:4 * i + 4]) for i in range(8)] if v.xmm else [[0, 0, 0, 0] for _ in range(8)]
        self.mxcsr, self.has_xmm, self.q = 0x1F80, bool(v.xmm), set()
        self.xorg = [("x", 4 * i) if v.xmm else None for i in range(8)]  # the input lane 0 of each xmm still holds
        self.rets, self.calls, self.steps, self.hit, self.pushed = v.rets, [], 0, set(), 0
        self.goals, self.sugg, self.recent = set(), [], collections.deque(maxlen=4)
        fpu.reset(self, v)

    def poke(self, a, b):
        if 0 <= a - SCR_BASE < SCR_SIZE:
            self.scr[a - SCR_BASE] = b
        elif 0 <= a - STK_BASE < STK_SIZE:
            self.stk[a - STK_BASE] = b
        elif self.big and 0 <= a - BIG_BASE < BIG_SIZE:
            self.over[a] = b
        elif 0 <= a - self.base < len(self.img):
            if any(lo <= a < hi for lo, hi in self.readonly):
                raise Fault("vector poke into read-only image at %08x" % a, a)
            if self.img[a - self.base] != b:
                self.vpokes.add(a)
            self.over[a] = b
        else:
            raise ValueError("poke outside the regions: %08x" % a)

    def own_load(self, o):
        if o[0] == "r":
            return o[1] in self.own
        if o[0] != "m" or not self.vpokes:
            return False
        a = self.ea(o)
        return any(b in self.vpokes and b not in self.wset for b in range(a, a + o[5] // 8))

    def load(self, a, n):
        o = a - SCR_BASE
        if 0 <= o <= SCR_SIZE - n:
            return int.from_bytes(self.scr[o:o + n], "little")
        o = a - STK_BASE
        if 0 <= o <= STK_SIZE - n:
            return int.from_bytes(self.stk[o:o + n], "little")
        o = a - self.base
        if 0 <= o <= len(self.img) - n:
            if self.over:
                return int.from_bytes(bytes(self.over.get(a + i, self.img[o + i]) for i in range(n)), "little")
            return int.from_bytes(self.img[o:o + n], "little")
        o = a - BIG_BASE
        if self.big and 0 <= o <= BIG_SIZE - n:
            return int.from_bytes(bytes(self.over.get(a + i, self.mem0[(o + i) % SCR_SIZE]) for i in range(n)), "little")
        raise Fault("read outside the regions", a, "read")

    def store(self, a, n, v):
        b = (v & ((1 << 8 * n) - 1)).to_bytes(n, "little")
        o = a - SCR_BASE
        if 0 <= o <= SCR_SIZE - n:
            self.scr[o:o + n] = b
        else:
            o = a - STK_BASE
            if 0 <= o <= STK_SIZE - n:
                self.stk[o:o + n] = b
            elif 0 <= a - self.base <= len(self.img) - n or self.big and 0 <= a - BIG_BASE <= BIG_SIZE - n:
                for i in range(n):
                    self.over[a + i] = b[i]
            else:
                raise Fault("write outside the regions", a, "write")
        self.wset.update(range(a, a + n))
        if self.shadow:
            for k in range(a - 3, a + n):
                self.shadow.pop(k, None)

    def ea(self, o):
        v = o[4]
        if o[1] is not None:
            v += self.r[o[1]]
        if o[2] is not None:
            v += self.r[o[2]] * o[3]
        if len(o) > 6 and o[6]:
            v += self.fs_base
        return v & M32

    def get(self, o):
        k = o[0]
        if k == "r":
            bits = o[2]
            if bits == 32:
                return self.r[o[1]]
            if bits == 16:
                return self.r[o[1]] & 0xFFFF
            return self.r[o[1]] & 0xFF if o[1] < 4 else (self.r[o[1] - 4] >> 8) & 0xFF
        if k == "i":
            return o[1]
        return self.load(self.ea(o), o[5] // 8)

    def put(self, o, v, org=None):
        if o[0] == "m":
            a = self.ea(o)
            self.store(a, o[5] // 8, v)
            if org is not None and o[5] == 32:
                self.shadow[a] = org
            return
        reg, bits = o[1], o[2]
        if bits == 32:
            self.r[reg], self.org[reg] = v & M32, org
        elif bits == 16:
            self.r[reg], self.org[reg] = (self.r[reg] & 0xFFFF0000) | (v & 0xFFFF), None
        elif reg < 4:
            self.r[reg], self.org[reg] = (self.r[reg] & 0xFFFFFF00) | (v & 0xFF), None
        else:
            self.r[reg - 4], self.org[reg - 4] = (self.r[reg - 4] & 0xFFFF00FF) | ((v & 0xFF) << 8), None

    def org32(self, o):
        """(slot, offset) of a 32-bit operand whose value is an input plus a constant, else None."""
        if o[0] == "r":
            return self.org[o[1]] if o[2] == 32 else None
        if o[0] != "m" or o[5] != 32:
            return None
        a = self.ea(o)
        if a in self.shadow:
            return self.shadow[a]
        w = self.wset
        if a in w or a + 1 in w or a + 2 in w or a + 3 in w or ENTRY_ESP - 4 < a < ENTRY_ESP + 4:
            return None
        return (("m", a), 0)

    def mutation(self, o, value):
        """(slot, new input value) that would make operand o hold value at this point of the run, or None."""
        if o[0] == "r":
            reg, bits = o[1], o[2]
            if bits == 8 and reg >= 4:
                g = self.org[reg - 4]
                return (g[0], (self.r[reg - 4] & 0xFFFF00FF) | ((value & 0xFF) << 8)) if g and g[1] == 0 else None
            g = self.org[reg]
            if g is None:
                return None
            if bits == 32:
                return g[0], (value - g[1]) & M32
            mask = (1 << bits) - 1
            return (g[0], (self.r[reg] & ~mask & M32) | (value & mask)) if g[1] == 0 else None
        if o[0] != "m":
            return None
        a, n = self.ea(o), o[5] // 8
        if n == 4 and a in self.shadow:
            g = self.shadow[a]
            return g[0], (value - g[1]) & M32
        if any(a + i in self.wset for i in range(n)) or a - n < ENTRY_ESP < a + 4:
            return None
        try:
            self.load(a, n)
        except Fault:
            return None
        return ("m", a, n), value & ((1 << 8 * n) - 1)

    def tag(self, t):
        self.goals.add((self.ins.addr, t))

    def want(self, t, o, value):
        """An edge worth a vector: operand o holding value here. True when a mutation for it was queued."""
        key = (self.ins.addr, t)
        if key in self.covered or key in self.goals:
            return False
        mut = self.mutation(o, value)
        if mut is not None:
            self.sugg.append((key, mut))
        else:  # the operand is computed: perturb the inputs loaded last (sign flipped, negated) and see
            for slot, entry in self.recent:
                self.sugg.append((key, (slot, entry ^ 0x80000000)))
                self.sugg.append((key, (slot, -entry & M32)))
        return mut is not None

    def need(self, mask):
        if self.undef & mask:
            raise Fault("reads an undefined flag at %08x" % self.ins.addr)

    def flags_word(self):
        return (self.cf | self.pf << 2 | self.af << 4 | self.zf << 6 | self.sf << 7 | self.df << 10 | self.of << 11)

    def mock(self, target, table, key):
        """A mocked callee: [esp] is its return address. Returns the address execution continues at."""
        fn = self.fn
        k = table.get(key)
        if k is None:
            if not fn.guess:
                raise Fault("callee stack purge not in the job")
            k = table[key] = self.guess_purge()
        if len(self.calls) >= self.call_limit:
            raise Fault("call limit")
        esp = self.r[4]
        try:
            words = struct.unpack("<9I", bytes(self.load(esp + i, 1) for i in range(36)))
        except Fault:
            raise Fault("stack pointer outside the stack at a call") from None
        self.calls.append("C %08x " % target + " ".join("%08x" % x for x in (*self.r, *words))
                          + (fpu.call_text(self) if self.has_fpu else ""))
        n = (len(self.calls) - 1) % 8
        self.r[0], self.org[0] = self.rets[n], (("k", n), 0)
        self.r[2], self.org[2] = self.rets[(n + 1) % 8] ^ 0x13579BDF, None
        self.r[1], self.org[1] = self.rets[(n + 2) % 8] ^ 0x2468ACE0, None
        self.cf = self.pf = self.af = self.zf = self.sf = self.of = 0
        self.undef = STATUS
        self.r[4] = (esp + 4 + k) & M32
        self.pushed = 0
        if self.has_fpu:
            fpu.mock(self, ("T" if table is fn.purge else "S", key), n)
        return words[0]

    def guess_purge(self):
        """Argument bytes a callee of unknown stack purge is taken to remove: none when the caller cleans up after
        the call, else the bytes pushed in the run of pushes before it. Any value is a legal mock (both sides use
        the job's); a realistic one keeps the vector valid."""
        ins = self.ins
        if ins.mn == "jmp":
            return 0
        nxt = self.fn.insns.get(ins.addr + ins.size)
        if nxt is not None and nxt.mn in ("add", "pop") and nxt.ops[0][:2] == ("r", 4 if nxt.mn == "add" else 1):
            return 0
        return self.pushed

    def run(self, fn, v, limit=STEP_LIMIT):
        """Runs fn on v to the return sentinel; a Fault makes the vector invalid."""
        self.reset(v)
        self.fn, self.limit = fn, limit
        if self.vpokes:
            self.vpokes = {a for a in self.vpokes if fn.addr <= a < (fn.end or 0)}
            if self.vpokes:
                self.r = _Registers(self.r)
                self.r.own = self.own
        pc, insns, guess = fn.addr, fn.insns, fn.guess
        try:
            while pc != SENTINEL:
                ins = insns.get(pc)
                if ins is None and pc in fn.purge:  # falls into the next function: a tail call (func.walk)
                    pc = self.mock(pc, fn.purge, pc)
                    continue
                if ins is None:
                    raise Fault("leaves the body at %08x" % pc)
                self.steps += 1
                if self.steps > limit:
                    raise Fault("step limit")
                self.hit.add(pc)
                self.ins = ins
                if ins.mn not in OPS:  # an instruction xbref has no model of: the vector is invalid, said why (never a KeyError
                    raise Fault("xbref has no model of %s" % ins.mn)  # that stops every function of the batch)
                if getattr(ins, "access", 0):
                    ops_seg.check(self, ins)
                nxt = OPS[ins.mn](self, ins)
                if guess:
                    if ins.mn == "push":
                        self.pushed += ins.ops[0][2] // 8 if ins.ops[0][0] == "r" else 4
                    elif ins.mn not in NO_PUSH_RESET:
                        self.pushed = 0
                pc = pc + ins.size if nxt is None else nxt
        finally:
            self.spent += self.steps

    def result(self, idx):
        """The record of a finished run, in the answer key's format."""
        out = ["V %d OK %s %08x %08x %d" % (idx, " ".join("%08x" % x for x in self.r), self.flags_word(), self.undef,
                                           self.steps)]
        out += self.calls
        ws, i = sorted(self.wset), 0
        while i < len(ws):
            j = i
            while j + 1 < len(ws) and ws[j + 1] == ws[j] + 1:
                j += 1
            out.append("W %08x %s" % (ws[i], bytes(self.load(a, 1) for a in ws[i:j + 1]).hex()))
            i = j + 1
        if self.q:  # float cases the Ghidra model is measured not to follow the processor on (slice_compare.py)
            out.append("Q " + " ".join(sorted(self.q)))
        if self.has_fpu:
            out.append(fpu.result(self))
        if self.has_xmm:
            out.append("X %s %08x" % (" ".join("%08x" % x for r in self.xmm for x in r), self.mxcsr))
        return out


from . import fpu, environment, ops_seg  # noqa: E402  (it needs Fault and op from this module)
