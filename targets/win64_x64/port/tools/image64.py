"""Stream PE file-backed spans. A zero-filled section still occupies its assigned RVA."""
from bisect import bisect_left
from hashlib import sha256
from mmap import mmap, ACCESS_READ
from struct import pack
from winx64.pe import PE, SparseImage, DENSE_LIMIT


def read_image(path):
    with path.open('rb') as f:
        raw = mmap(f.fileno(), 0, access=ACCESS_READ)
    try:
        pe = PE(raw)
        pe.source = path.resolve()
        pe.digest = sha256(raw).hexdigest()
        opt = int.from_bytes(raw[60:64], 'little') + 24
        pe.head = int.from_bytes(raw[opt+60:opt+64], 'little')
        if not isinstance(pe.buf, SparseImage):
            raw.close()
        return pe
    except Exception:
        raw.close()
        raise


class Relocated(SparseImage):
    """Keep sparse DIR64 overlays separate from the read-only source file."""
    def __init__(self, pe, base):
        if not pe.relocs:
            raise ValueError('fixed image')
        super().__init__(pe.buf.raw, len(pe.buf), pe.buf.spans)
        self.at = sorted(pe.relocs)
        self.values = [pack('<Q', (pe.word(r, 'Q') + base - pe.base) % (1<<64)) for r in self.at]

    def __getitem__(self, key):
        original = super().__getitem__(key)
        scalar = isinstance(key, int)
        lo = key % self.size if scalar else key.indices(self.size)[0]
        hi = lo + (1 if scalar else len(original))
        i = bisect_left(self.at, lo-7)
        if i == len(self.at) or self.at[i] >= hi:
            return original
        if scalar:
            return self.values[i][lo-self.at[i]]
        out = bytearray(original)
        while i < len(self.at) and self.at[i] < hi:
            r = self.at[i]
            a,b = max(lo,r),min(hi,r+8)
            out[a-lo:b-lo] = self.values[i][a-r:b-r]
            i += 1
        return bytes(out)


def ranges(pe):
    if not isinstance(pe.buf, SparseImage):
        yield 0, pe.head
        for s in pe.sections:
            yield s.start, s.end
        return
    # A relocation can materialize bytes in a virtual zero tail.
    spans = [(a,b) for a,b,_ in pe.buf.spans if b>a]
    if isinstance(pe.buf, Relocated):
        spans.extend((r,r+8) for r in pe.buf.at)
    lo = hi = 0
    for a,b in sorted(spans):
        if a>hi:
            yield lo,hi
            lo = a
        hi = max(hi,b)
    yield lo,hi


def chunks(pe, overlap=0):
    for lo,hi in ranges(pe):
        for at in range(lo,hi,1<<20):
            yield at, pe.buf[at:min(at+(1<<20)+overlap,hi)]


def populated(pe):
    """Skip all-zero pages even inside a partially initialized section."""
    zero = bytes(4096)
    for at,block in chunks(pe):
        run = 0
        for i in range(0,len(block),4096):
            if block.startswith(zero,i) or (len(block)-i<4096 and not any(block[i:])):
                if run<i:
                    yield at+run,block[run:i]
                run = i+4096
        if run<len(block):
            yield at+run,block[run:]


def write_image(path, modules):
    main = next(iter(modules.values()))
    size = max(p.offset+len(p.buf) for p in modules.values())
    spans = []
    digest = sha256()
    with path.open('wb') as f:
        for p in modules.values():
            if size <= DENSE_LIMIT:
                pad = bytes(p.offset-f.tell())
                f.write(pad)
                f.write(p.buf)
                digest.update(pad)
                digest.update(p.buf)
                continue
            for at,block in populated(p):
                r = p.offset+at
                if spans and sum(spans[-1]) == r:
                    spans[-1][1] += len(block)
                else:
                    spans.append([r,len(block)])
                f.write(block)
                digest.update(block)
    for start,n in spans:
        digest.update(pack('<II',start,n))
    return size, spans, main.digest if len(modules)==1 else digest.hexdigest()
