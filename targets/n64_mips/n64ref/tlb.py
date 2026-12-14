"""32 paired-page translations keyed by VPN2, ASID and region."""


class Fault(Exception):
    def __init__(self, code, address=None, refill=False):
        self.code, self.address, self.refill = code, address, refill
        super().__init__(code, address)


class TLB:
    def __init__(self):
        self.entries = [None] * 32

    def probe(self, addr, asid):
        for index, entry in enumerate(self.entries):
            if entry is None:
                continue
            mask, tag, lo0, lo1 = entry
            if (addr ^ tag) & 0xc00000ffffffe000 & ~mask:
                continue
            if lo0 & lo1 & 1 or not ((tag ^ asid) & 255):
                return index
        return 0x80000000

    def translate(self, addr, asid, write=False):
        if 0x80000000 <= addr & 0xffffffff < 0xc0000000 and addr >> 32 in (0, 0xffffffff):
            return addr & 0x1fffffff
        if 0x80000000 <= addr <= 0xffffffff:
            addr |= 0xffffffff00000000
        index = self.probe(addr, asid)
        if index >= 32:
            raise Fault(3 if write else 2, addr, True)
        mask, _, lo0, lo1 = self.entries[index]
        size = (mask + 0x2000) >> 1
        page = lo1 if addr & size else lo0
        if not page & 2:
            raise Fault(3 if write else 2, addr)
        if write and not page & 4:
            raise Fault(1, addr)
        return (((page >> 6) << 12) & -size) | (addr & (size - 1))

    def execute(self, func, cp):
        index = cp[0] & 31
        if func == 1:
            cp[5], cp[10], cp[2], cp[3] = self.entries[index] or (0, 0, 0, 0)
        elif func in (2, 6):
            self.entries[index if func == 2 else cp[1] & 31] = (
                cp[5] & 0x1ffe000, cp[10], cp[2], cp[3])
        elif func == 8:
            cp[0] = self.probe(cp[10], cp[10])
        else:
            raise Fault(10)
