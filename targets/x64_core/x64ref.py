"""Independent integer slice interpreter. Python integers model wide arithmetic.
Only closed slices use this secondary oracle. Refuse unmodelled ops explicitly.
"""
from x64.decode import K, R, Reg, MASK, name, number, size, Flow


class Unsupported(Exception):
    pass


def signed(x, w):
    return (x & ((1 << (w-1))-1)) - (x & (1 << (w-1)))


def cond(cc, flags):
    of, sf, zf, pf, cf = [bool(flags & bit) for bit in (2048, 128, 64, 4, 1)]
    tests = (of, cf, zf, cf or zf, sf, pf, sf != of, zf or sf != of)
    return int(tests[(cc-1)//2]) ^ ((cc-1) & 1)


class Machine:
    def __init__(self, state):
        self.r = state.regs[:]
        self.pages = {a: bytearray(data) for a, data in state.pages.items()}

    def address(self, i):
        if i.memory_segment in (R.FS, R.GS):
            raise Unsupported
        a = i.memory_displacement
        for r, scale in ((i.memory_base, 1), (i.memory_index, i.memory_index_scale)):
            if r and not Reg.is_ip(r):
                a += self.r[number(r)]*scale
        return a & (0xffffffff if any(Reg.is_gpr32(r) or r == R.EIP
                                      for r in (i.memory_base, i.memory_index)) else MASK)

    def mem(self, a, n, v=None):
        result = 0
        for j in range(n):
            page, off = (a+j) & -4096, (a+j) & 4095
            if v is not None:
                self.pages[page][off] = (v >> (8*j)) & 255
            result |= self.pages[page][off] << (8*j)
        return result

    def operand(self, i, j, v=None):
        kind, r = i.op_kind(j), i.op_register(j)
        n = size(i, j)
        if kind == K.MEMORY:
            return self.mem(self.address(i), n, v)
        if K.IMMEDIATE8 <= kind <= K.IMMEDIATE32TO64:
            return i.immediate(j)
        if not Reg.is_gpr(r):
            raise Unsupported
        shift = 8 if R.AH <= r <= R.BH else 0
        mask = (1 << (8*n))-1
        idx = number(r)
        if v is not None:
            keep = self.r[idx] & ~(mask << shift) if n < 4 else 0
            self.r[idx] = keep | ((v & mask) << shift)
        return self.r[idx] >> shift & mask

    def alu(self, op, w, a, b):
        mask = (1 << w)-1
        a &= mask
        b &= mask
        carry = self.r[17] & 1 if op in ('adc', 'sbb') else 0
        if op in ('sub', 'sbb', 'cmp', 'dec', 'neg'):
            raw = a-b-carry
            s = signed(a, w)-signed(b, w)-carry
        elif op in ('add', 'adc', 'inc'):
            raw = a+b+carry
            s = signed(a, w)+signed(b, w)+carry
        else:
            raw = {'test': a & b, 'and': a & b, 'or': a | b, 'xor': a ^ b}[op]
            s = signed(raw, w)
        v = raw & mask
        f = 1 if raw != v else 0
        if signed(v, w) != s:
            f |= 2048
        if (a ^ b ^ v) & 16:
            f |= 16
        if not v:
            f |= 64
        if signed(v, w) < 0:
            f |= 128
        if not (v & 255).bit_count() % 2:
            f |= 4
        changed = 0x8d4 if op in ('inc', 'dec') else 0x8d5
        self.r[17] = (self.r[17] & ~changed) | (f & changed)
        return v

    def step(self, i):
        m = name(i)
        r = self.r
        r[16] = i.next_ip
        get = lambda j: self.operand(i, j)
        put = lambda v: self.operand(i, 0, v)
        if m in ('nop', 'endbr64'):
            return
        if m == 'ret':
            r[16] = self.mem(r[4], 8)
            r[4] += i.stack_pointer_increment
        elif m == 'push':
            v = get(0)
            r[4] += i.stack_pointer_increment
            self.mem(r[4], -i.stack_pointer_increment, v)
        elif m == 'pop':
            v = self.mem(r[4], i.stack_pointer_increment)
            r[4] += i.stack_pointer_increment
            put(v)
        elif i.flow_control == Flow.UNCONDITIONAL_BRANCH:
            r[16] = i.near_branch_target
        elif i.condition_code and m.startswith('j'):
            if cond(i.condition_code, r[17]):
                r[16] = i.near_branch_target
        elif i.condition_code and m.startswith('set'):
            put(cond(i.condition_code, r[17]))
        elif i.condition_code and m.startswith('cmov'):
            put(get(1) if cond(i.condition_code, r[17]) else get(0))
        elif m in ('mov', 'movzx', 'movsx', 'movsxd'):
            v = get(1)
            put(signed(v, size(i, 1)*8) if m.startswith('movs') else v)
        elif m == 'lea':
            put(self.address(i))
        elif m == 'cqo':
            r[2] = MASK if r[0] >> 63 else 0
        elif m == 'not':
            put(~get(0))
        elif m in ('add', 'adc', 'sub', 'sbb', 'test', 'cmp', 'inc', 'dec', 'neg', 'xor', 'and', 'or'):
            a, b = get(0), get(1) if i.op_count > 1 else 1
            if m == 'neg':
                a, b = 0, a
            v = self.alu(m, size(i, 0)*8, a, b)
            if m not in ('test', 'cmp'):
                put(v)
        elif m in ('mul', 'imul', 'div', 'idiv') and size(i, 0) == 8:
            sign = m.startswith('i')
            cast = lambda v: signed(v, 64) if sign else v
            if m.endswith('mul'):
                a = r[0] if i.op_count == 1 else get(i.op_count-2)
                v = cast(a)*cast(get(i.op_count-1))
                r[17] = (r[17] & ~2049) | (2049 if cast(v & MASK) != v else 0)
                if i.op_count == 1:
                    r[0], r[2] = v & MASK, (v >> 64) & MASK
                else:
                    put(v)
            else:
                dividend = (cast(r[2]) << 64) | r[0]
                divisor = cast(get(0))
                q = abs(dividend)//abs(divisor)
                if (dividend < 0) != (divisor < 0):
                    q = -q
                if cast(q & MASK) != q:
                    raise OverflowError
                r[0], r[2] = q & MASK, (dividend-q*divisor) & MASK
        else:
            raise Unsupported(m)

    def run(self, f):
        for _ in range(2048):
            i = f.code.get(self.r[16])
            if i is None:
                raise Unsupported
            self.step(i)
            if name(i) == 'ret':
                return self
        raise Unsupported
