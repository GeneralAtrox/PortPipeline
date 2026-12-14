"""Direct MIPS III execution from guest words, independent of mipstranslate."""
from .fpu import FPU, signed, MASK
from .tlb import TLB, Fault

U32 = 0xffffffff


def divide(a, b, width, unsigned):
    mask = (1 << width) - 1
    a, b = ((x & mask if unsigned else signed(x, width)) for x in (a, b))
    q = abs(a) // abs(b) if b else -1
    if (a < 0) != (b < 0):
        q = -q
    return signed(a - q * b, width) & MASK, signed(q, width) & MASK


def test(cond, a, b):
    return {0: signed(a) >= signed(b), 1: a >= b, 2: signed(a) < signed(b),
            3: a < b, 4: a == b, 6: a != b}[cond]


class CPU(FPU):
    def __init__(self, pc=0x80000400):
        super().__init__()
        self.pc = pc
        self.r = [0] * 32
        self.cp = [0] * 32
        self.cp[1], self.cp[12], self.cp[15] = 31, 0x20000000, 0xb22
        self.hi = self.lo = 0
        self.tlb = TLB()
        self.pending = self.reserved = None
        self.mem, self.writes, self.initial = {}, {}, {}
        self.io, self.calls, self.trace = [], [], []
        self.image, self.base = b"", 0
        self.mock = False
        self.call_step = 17
        self.pointer_slots = []
        self.code = range(0)
        self.ticks = 0

    def phys(self, address, size, write):
        if address & (size - 1):
            raise Fault(5 if write else 4, address)
        p = self.tlb.translate(address & MASK, self.cp[10], write)
        if self.mock and not write and p in self.code:
            raise ValueError("read from instruction memory")
        return p

    def load(self, address, size):
        p = self.phys(address, size, False)
        value = 0
        for a in range(p, p + size):
            offset = a - self.base
            if a not in self.mem and 0 <= offset < len(self.image):
                self.initial[a] = self.image[offset]
            value = value * 256 + self.mem.get(a, self.initial.get(a, 0))
        if p >= 0x800000:
            self.io.append((0, p, size, value))
            self.trace.extend(self.io[-1])
        return value

    def store(self, address, size, value):
        p = self.phys(address, size, True)
        if p >= 0x800000:
            self.io.append((1, p, size, value & ((1 << (8*size)) - 1)))
            self.trace.extend(self.io[-1])
        for i in range(size):
            self.mem[p+i] = self.writes[p+i] = value >> (8*(size-i-1)) & 255
        self.reserved = None

    def memory(self, op, t, addr):
        r = self.r
        if op == 47:  # CACHE, coherent memory
            return
        if op in (26, 27, 34, 38, 42, 44, 45, 46):
            n = 8 if op in (26, 27, 44, 45) else 4
            left = op in (26, 34, 42, 44)
            k = addr % n
            buf = bytearray((r[t] & ((1 << (8*n))-1)).to_bytes(n, "big"))
            for i in range(n-k if left else k+1):
                j = i if left else n-k-1+i
                at = addr+i if left else addr-k+i
                if op >= 40:
                    self.store(at, 1, buf[j])
                else:
                    buf[j] = self.load(at, 1)
            if op < 40:
                r[t] = int.from_bytes(buf, "big", signed=True)
            return
        size = {32:1,33:2,35:4,36:1,37:2,39:4,40:1,41:2,43:4,48:4,49:4,52:8,53:8,55:8,
                56:4,57:4,60:8,61:8,63:8}.get(op)
        if not size:
            raise Fault(10)
        if op in (56, 60):
            ok = self.reserved == self.phys(addr, size, True)
            if ok:
                self.store(addr, size, r[t])
            self.reserved = None
            r[t] = int(ok)
        elif op in (57, 61):
            self.store(addr, size, self.get(t, size*8))
        elif op in (40, 41, 43, 63):
            self.store(addr, size, r[t])
        elif op in (49, 53):
            self.put(t, self.load(addr, size), size*8)
        else:
            value = self.load(addr, size)
            if self.mock and op==35 and value==0 and 0x80000000<=addr<0xc0000000:
                physical = addr & 0x1fffffff
                if physical < 0x800000 and not any(physical+j in self.writes for j in range(4)):
                    self.pointer_slots.append(physical)
            r[t] = value if op in (36, 37, 39) else signed(value, size*8)
            if op in (48, 52):
                self.reserved = self.phys(addr, size, False)
                self.cp[17] = self.reserved >> 4

    def exception(self, fault, delay):
        cp = self.cp
        first = not cp[12] & 2
        if first:
            cp[14] = signed(self.pc - 4*delay, 32) & MASK
            cp[13] = cp[13] & 0x7fffffff | delay << 31
        cp[13] = cp[13] & ~124 | fault.code << 2
        if fault.address is not None:
            cp[8] = fault.address & MASK
            if fault.code <= 3:
                cp[10] = cp[8] & 0xc00000ffffffe000 | cp[10] & 255
                cp[20] = (cp[20] & ~0x1ffffffff | (cp[8] >> 31 & 0x180000000)
                          | (cp[8] >> 9 & 0x7ffffff0))
                cp[4] = cp[4] & ~0x7fffff | (cp[8] >> 9 & 0x7ffff0)
        cp[12] |= 2
        self.pending = self.reserved = None
        base = 0xbfc00200 if cp[12] & 0x400000 else 0x80000000
        self.pc = base + (0 if first and fault.refill else 0x180)

    def write_cp(self, reg, value):
        cp = self.cp
        if reg in (1,8,15,27):
            return
        masks = {0:0x8000003f, 2:0x3fffffff, 3:0x3fffffff, 4:MASK ^ 0x7fffff,
                 5:0x1ffe000, 6:31, 9:U32, 10:0xc00000ffffffe0ff, 11:U32,
                 12:0xff57ffff, 13:0x300, 16:0x0f00800f, 17:U32, 19:15,
                 20:MASK ^ 0x1ffffffff, 26:0xff, 28:0x0fffffc0, 29:0}
        mask = masks.get(reg,MASK)
        cp[reg] = cp[reg] & ~mask | value & mask
        if reg==11:
            cp[13] &= ~0x8000
        if reg==6:
            cp[1] = 31

    def step(self, word=None):
        delay = self.pending is not None
        try:
            if self.cp[12] & 7 == 1 and self.cp[12] & self.cp[13] & 0xff00:
                raise Fault(0)
            self.execute(self.load(self.pc, 4) if word is None else word)
        except Fault as fault:
            self.exception(fault, delay)
            if self.mock:
                raise
        finally:
            self.r[0] = 0
            self.ticks += 1
            if self.ticks % 2 == 0:
                self.cp[9] = (self.cp[9] + 1) & U32
                if self.cp[9] == self.cp[11]:
                    self.cp[13] |= 0x8000
            self.cp[1] = 31 if self.cp[1] <= self.cp[6] else self.cp[1] - 1

    def execute(self, w):
        op, s, t, d, h, fn = w >> 26, w >> 21 & 31, w >> 16 & 31, w >> 11 & 31, w >> 6 & 31, w & 63
        imm, u = signed(w, 16), w & 65535
        pc, r, cp = self.pc, self.r, self.cp
        a, b = r[s], r[t]
        if op in (17,49,53,57,61) and not cp[12] & 0x20000000:
            cp[13] = cp[13] & ~0x30000000 | 0x10000000
            raise Fault(11)
        if op in (18,50,54,58,62):
            cp[13] = cp[13] & ~0x30000000 | 0x20000000
            raise Fault(11)
        pending, self.pending = self.pending, None
        next_pc = pc + 4

        def branch(cond, likely=False, dest=None, link=0):
            nonlocal next_pc
            if link:
                r[link] = signed(pc+8, 32) & MASK
            if not cond and likely:
                next_pc = pc + 8
            else:
                target = pc + 4 + imm*4 if dest is None else dest
                self.pending = ((target if cond else pc+8) & U32, bool(link and cond))

        def add(x, y, width, trap):
            value = signed(x, width) + y
            result = signed(value, width)
            if trap and value != result:
                raise Fault(12)
            return result

        if op == 0:
            if fn in (0,2,3,4,6,7,20,22,23,56,58,59,60,62,63):
                width = 32 if fn < 8 else 64
                shift = a % width if fn in (4,6,7,20,22,23) else h + 32*(fn >= 60)
                src = signed(b, width) if fn & 1 else b & ((1 << width)-1)
                r[d] = signed(src >> shift if fn & 2 else src << shift, width)
            elif fn in (8,9):
                branch(True, dest=a, link=d if fn == 9 else 0)
            elif fn in (12,13):
                raise Fault(fn-4)
            elif fn == 15:
                pass
            elif 16 <= fn <= 19:
                if fn == 17:
                    self.hi = a
                elif fn == 19:
                    self.lo = a
                else:
                    r[d] = self.hi if fn == 16 else self.lo
            elif 24 <= fn <= 31:
                width = 64 if fn & 4 else 32
                if fn & 2:
                    self.hi, self.lo = divide(a, b, width, fn & 1)
                else:
                    x, y = ((v % (1<<width) if fn & 1 else signed(v, width)) for v in (a,b))
                    self.hi, self.lo = (signed(x*y >> k, width) & MASK for k in (width,0))
            elif fn in (32,33,34,35,44,45,46,47):
                width = 32 if fn < 36 else 64
                r[d] = add(a, (-1 if fn & 2 else 1) * signed(b, width), width, not fn & 1)
            elif 36 <= fn <= 39:
                r[d] = (a & b, a | b, a ^ b, ~(a | b))[fn-36]
            elif fn in (42,43):
                r[d] = int(test(fn-40, a, b))
            elif fn in (48,49,50,51,52,54):
                if test(fn-48, a, b):
                    raise Fault(13)
            else:
                raise Fault(10)
        elif op == 1:
            if t in (8,9,10,11,12,14):
                if test(t-8, a, imm & MASK):
                    raise Fault(13)
            elif t in (0,1,2,3,16,17,18,19):
                branch((signed(a) >= 0) == bool(t & 1), t & 2, link=31 if t & 16 else 0)
            else:
                raise Fault(10)
        elif op in (2,3):
            branch(True, dest=((pc+4) & 0xf0000000) | ((w & 0x3ffffff) << 2), link=31 if op == 3 else 0)
        elif op in (4,5,6,7,20,21,22,23):
            branch((a == b, a != b, signed(a) <= 0, signed(a) > 0)[op & 3], op >= 20)
        elif op in (8,9,24,25):
            r[t] = add(a, imm, 32 if op < 16 else 64, not op & 1)
        elif 10 <= op <= 15:
            r[t] = int((signed(a) < imm, a < (imm & MASK), a & u, a | u, a ^ u, signed(u<<16,32))[op-10])
        elif op == 16:
            if s in (0,1):
                r[t] = signed(cp[d],32) if not s else cp[d]
            elif s in (4,5):
                self.write_cp(d, signed(b,32) & MASK if s==4 else b)
            elif s == 16 and fn == 24:
                bit = 4 if cp[12] & 4 else 2
                next_pc = cp[30 if bit == 4 else 14]
                cp[12] &= ~bit
                self.reserved = None
            elif s == 16:
                self.tlb.execute(fn, cp)
            else:
                raise Fault(10)
        elif op == 17:
            if s == 8:
                branch(bool(self.fcsr & 0x800000) == bool(t & 1), t & 2)
            else:
                self.cop1(s, t, d, h, fn)
        elif op >= 26:
            self.memory(op, t, (a + imm) & U32)
        else:
            raise Fault(10)
        r[d] &= MASK
        r[t] &= MASK
        self.pc = next_pc & U32
        if pending:
            self.pc, call = pending
            if self.mock and call:
                self.calls.append((self.pc, *r[4:12], *[self.get(i,64) for i in (12,14)]))
                self.trace.extend((2,*self.calls[-1]))
                stride = 64 if self.call_step >> 63 else 17
                r[2] = (self.call_step + (len(self.calls)-1)*stride) & MASK
                self.pc = r[31] & U32
