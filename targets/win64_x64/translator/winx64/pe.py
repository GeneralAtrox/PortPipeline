"""Bounded PE32+ reader. Metadata uses RVAs, discovery and translation use VAs."""
from bisect import bisect_right
from contextlib import contextmanager
from dataclasses import dataclass
from mmap import mmap, ACCESS_READ
from .eh import attach
from uuid import UUID
from struct import calcsize, unpack_from, pack_into


def check(ok, why):
    if not ok:
        raise ValueError(why)


@dataclass(frozen=True)
class Section:
    name: str
    start: int
    end: int
    flags: int


@dataclass(frozen=True)
class Unwind:
    end: int
    version: int
    flags: int
    prologue: int
    frame: int
    codes: bytes
    chain: tuple | None
    handler: int | None
    row: int = -1


DENSE_LIMIT = 512 << 20


class SparseImage:
    """Translate RVA slices to file offsets, zero-filling gaps and virtual tails."""
    def __init__(self, raw, size, spans):
        self.raw, self.size, self.spans = raw, size, spans
        self.starts = [start for start, _, _ in spans]

    def __len__(self):
        return self.size

    def __getitem__(self, key):
        if isinstance(key, int):
            if key < 0:
                key += self.size
            if not 0 <= key < self.size:
                raise IndexError(key)
            start, end, offset = self.spans[bisect_right(self.starts, key)-1]
            return self.raw[offset+key-start] if key < end else 0
        lo, hi, step = key.indices(self.size)
        check(step == 1 and hi-lo <= 16 << 20, 'sparse read bounds')
        if hi <= lo:
            return b''
        j = bisect_right(self.starts, lo)-1
        start, end, offset = self.spans[j]
        if hi <= end:
            return bytes(self.raw[offset+lo-start:offset+hi-start])
        out = bytearray(hi-lo)
        for start, end, offset in self.spans[j:]:
            if start >= hi:
                break
            a, b = max(start, lo), min(end, hi)
            if a < b:
                out[a-lo:b-lo] = self.raw[offset+a-start:offset+b-start]
        return bytes(out)

    def find(self, needle, start, end):
        at = self[start:end].find(needle)
        return at+start if at >= 0 else -1


class PE:
    @classmethod
    @contextmanager
    def open(cls, path):
        """Read as ordinary file data. Keep lazy section reads inside this scope."""
        with open(path, 'rb') as source, mmap(source.fileno(), 0, access=ACCESS_READ) as raw:
            yield cls(raw)

    def __init__(self, raw):
        def hdr(fmt, at):
            check(at + calcsize('<'+fmt) <= len(raw), 'short header')
            return unpack_from('<'+fmt, raw, at)

        nt, = hdr('I', 60)
        check(raw[:2] == b'MZ' and nt >= 64, 'DOS')
        sig, arch, n, sz, flags = hdr('4sHH12xHH', nt)
        check(sig == b'PE\0\0' and arch == 0x8664 and 0 < n <= 96, 'AMD64')
        h = nt + 24
        magic, self.entry, self.base = hdr('H14xI4xQ', h)
        size, head = hdr('II', h+56)
        count, = hdr('I', h+108)
        check(magic == 523 and count <= 16 and sz >= 112+8*count, 'PE32+')
        check(h+sz+40*n <= head <= min(size, len(raw)) and size <= 2 << 30
              and self.base + size <= 1 << 64, 'image bounds')
        self.sections = []
        spans = [(0, head, 0)]
        prev = head
        for j in range(n):
            name, vs, r, length, off, attr = hdr('8sIIII12xI', h+sz+40*j)
            end = r + max(length, vs)
            check(prev <= r < end <= size and (not length or head <= off <= len(raw)-length),
                  'overlap or truncated section')
            self.sections.append(Section(name.rstrip(b'\0').decode('ascii'), r, end, attr))
            spans.append((r, r+length, off))
            prev = end
        if size > DENSE_LIMIT:
            self.buf = SparseImage(raw, size, spans)
        else:
            buf = bytearray(size)
            for start, end, off in spans:
                buf[start:end] = raw[off:off+end-start]
            self.buf = bytes(buf)
        self.code = [(self.base+s.start, self.base+s.end) for s in self.sections if s.flags & 0x20000000]
        check(not self.entry or self.executable(self.base+self.entry), 'entry')
        self.dirs = [(0, 0)] * 16
        for j in range(count):
            r, length = hdr('II', h+112+8*j)
            if length:
                if j == 4:
                    check(r and r+length <= len(raw), 'certificate')
                else:
                    self.span(r, length)
                self.dirs[j] = r, length
        self.relocs = list(self.relocations())
        self.imports = list(self.thunks(False))
        self.delay = list(self.thunks(True))
        self.exports = dict(self.symbols())
        self.tls, self.callbacks = self.static_tls()
        self.guard = list(self.cfg())
        self.handler_data = {}
        self.unwind, self.owners = self.pdata()
        self.starts = sorted(self.owners)
        attach(self, self.handler_data)
        self.codeview = list(self.rsds())

    def rsds(self):
        r, n = self.dirs[6]
        for at in range(r, r+n-27, 28):
            kind, length, p = self.fields('III', at+12)
            if kind == 2 and length >= 25 and p:
                self.span(p, length)
                if self.buf[p:p+4] == b'RSDS':
                    name = self.buf[p+24:p+length].split(b'\0', 1)[0].decode('utf-8', 'replace')
                    yield str(UUID(bytes_le=self.buf[p+4:p+20])), self.word(p+20), name

    def executable(self, va):
        return any(lo <= va < hi for lo, hi in self.code)

    def span(self, r, size):
        check(size >= 0 and any(s.start <= r < s.end and r+size <= s.end
                                for s in self.sections), f'bad RVA {r:x}+{size:x}')
        return r

    def fields(self, fmt, r):
        n = calcsize('<'+fmt)
        self.span(r, n)
        if isinstance(self.buf, SparseImage):
            return unpack_from('<'+fmt, self.buf[r:r+n])
        return unpack_from('<'+fmt, self.buf, r)

    def word(self, r, fmt='I'):
        return self.fields(fmt, r)[0]

    def string(self, r):
        end = self.buf.find(b'\0', self.span(r, 1), r+65536)
        check(end >= 0, 'unterminated string')
        self.span(r, end+1-r)
        return self.buf[r:end].decode('ascii')

    def relocations(self):
        p, n = self.dirs[5]
        end = p+n
        while p < end:
            page, length = self.fields('II', p)
            check(8 <= length <= end-p and length % 2 == 0 and not page % 4096, 'reloc block')
            for at in range(p+8, p+length, 2):
                e = self.word(at, 'H')
                check(e >> 12 in (0, 10), 'unsupported relocation')
                if e >> 12:
                    yield self.span(page+(e & 4095), 8)
            p += length

    def relocated(self, base):
        check(base == self.base or self.relocs, 'fixed image')
        check(len(self.buf) <= DENSE_LIMIT, 'dense relocation bounds')
        out = bytearray(self.buf)
        for at in self.relocs:
            pack_into('<Q', out, at, (self.word(at, 'Q')+base-self.base) % (1 << 64))
        return out

    def thunks(self, delay):
        r, length = self.dirs[13 if delay else 1]
        step = 32 if delay else 20
        for p in range(r, r+length-step+1, step):
            row = self.fields('8I' if delay else '5I', p)
            if not any(row):
                return
            if delay:
                attr, name, _, iat, lookup, *_ = row
                check(attr == 1, 'delay descriptor requires RVAs')
            else:
                lookup, _, _, name, iat = row
            dll = self.string(name)
            lookup = lookup or iat
            while True:
                t = self.word(lookup, 'Q')
                self.span(iat, 8)
                if not t:
                    break
                if t >> 63:
                    check(t & 0x7fffffffffff0000 == 0, 'ordinal')
                    symbol = t & 65535
                else:
                    self.span(t, 3)
                    symbol = self.string(t+2)
                yield dll, symbol, iat
                lookup += 8
                iat += 8
        check(not length, 'import terminator')

    def symbols(self):
        r, size = self.dirs[0]
        if not size:
            return
        check(size >= 40, 'export directory')
        first, count, n, eat, names, indexes = self.fields('6I', r+16)
        out = {}
        for j in range(count):
            v = self.word(eat+4*j)
            if v:
                if r <= v < r+size:
                    value = self.string(v)
                    check(v+len(value) < r+size and '.' in value, 'forwarder')
                else:
                    value = self.span(v, 1)
                out[j] = value
                yield first+j, value
        for j in range(n):
            idx = self.word(indexes+2*j, 'H')
            check(idx in out, 'export ordinal')
            yield self.string(self.word(names+4*j)), out[idx]

    def static_tls(self):
        r, n = self.dirs[9]
        if not n:
            return None, []
        check(n >= 40, 'TLS')
        lo, hi, index, table, zeros, flags = self.fields('4QII', r)
        if lo or hi:
            self.span(lo-self.base, hi-lo)
        callbacks = []
        if table:
            at = table-self.base
            while va := self.word(at, 'Q'):
                check(self.executable(va), 'TLS callback')
                callbacks.append(va-self.base)
                at += 8
        return (self.buf[lo-self.base:hi-self.base], zeros, self.span(index-self.base, 4)), callbacks

    def cfg(self):
        r, n = self.dirs[10]
        if n >= 148 and self.word(r) >= 148:
            table, count, flags = self.fields('QQI', r+128)
            stride = 4+(flags >> 28)
            if count:
                self.span(table-self.base, count*stride)
                for i in range(count):
                    target = self.word(table-self.base+i*stride)
                    check(self.executable(self.base+target), 'CFG')
                    yield target

    def pdata(self):
        r, n = self.dirs[3]
        check(n % 12 == 0, 'runtime functions')
        unwind, owners, records = {}, {}, {}
        rows, empty = [], []
        for row, at in enumerate(range(r, r+n, 12)):
            a, b, x = self.fields('III', at)
            if a == b == 0:  # linker padding, even with a nonzero unwind RVA
                continue
            if a == b:
                empty.append((a, x, row))
                continue
            check(0 < a < b and any(lo <= self.base+a and self.base+b <= hi
                                    for lo, hi in self.code), f'function bounds at row {row}')
            rows.append((a, b, x, row))
        if empty:
            # Linkers can emit zero-width unwind rows for discarded fragments.
            # Require dedicated v1 records at real boundaries or aligned padding.
            edges = {v for a, b, _, _ in rows for v in (a, b, (b+15) & ~15)}
            used = {x for _, _, x, _ in rows}
            for a, x, row in empty:
                check(a in edges and self.executable(self.base+a) and x not in used
                      and not x % 4 and self.word(x, 'H') == 1, f'empty function at row {row}')
                self.unwind_info(a, a, x, row)
                used.add(x)
        prev = None
        for a, b, x, row in sorted(rows):
            if prev is not None and a < prev.end:
                raise ValueError(f'overlapping functions at rows {prev.row} and {row}')
            records[a] = (a, b, x)
            try:
                prev = unwind[a] = self.unwind_info(a, b, x, row)
            except ValueError as exc:
                raise ValueError(f'{exc} at row {row}') from exc
        for start in records:
            seen = set()
            a = start
            while chain := unwind[a].chain:
                check(a not in seen and records.get(chain[0]) == chain,
                      f'invalid unwind chain at row {unwind[a].row}')
                seen.add(a)
                a = chain[0]
            owners[start] = a
        return unwind, owners

    def unwind_info(self, a, b, x, row):
        desc, pro, slots, frame = self.fields('4B', x)
        flags = desc >> 3
        check(desc & 7 in (1, 2) and flags <= 4, 'unwind header')
        tail = x+4+((slots+1) & ~1)*2
        self.span(x, tail-x)
        chain = self.fields('III', tail) if flags == 4 else None
        handler = self.word(tail) if flags & 3 else None
        if handler:
            self.handler_data[a] = tail+4
        return Unwind(b, desc & 7, flags, pro, frame, self.buf[x+4:x+4+2*slots], chain, handler, row)
