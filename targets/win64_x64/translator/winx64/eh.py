"""RVA-only language data discovery. Never follow host pointers or invoke handlers."""
from bisect import bisect_right
from collections import defaultdict
from dataclasses import dataclass
from iced_x86 import Decoder, InstructionInfoFactory
from x64.decode import Flow, R, name
from .noreturn import writes


@dataclass(frozen=True, slots=True)
class Handler:
    kind: str
    entries: tuple = ()
    catch: bool = False
    gs: bool = False
    catches: tuple = ()


def require(test):
    if not test:
        raise ValueError('invalid language data')


class Cursor:
    def __init__(self, pe, r):
        self.pe, self.pos = pe, r
        self.end = next((s.end for s in pe.sections if s.start <= r < s.end), 0)
        require(self.end)

    def take(self, n):
        p = self.pos
        self.pos += n
        require(self.pos <= self.end)
        return int.from_bytes(self.pe.buf[p:self.pos], 'little')

    def uint(self):
        """FH4 compressed unsigned integer, including the five-byte escape."""
        first = self.take(1)
        n = ((first ^ (first+1)) & 31).bit_length()
        if n == 5:
            return self.take(4)
        return (first | self.take(n-1) << 8) >> n

    def uleb(self):
        v = 0
        for shift in range(0, 35, 7):
            b = self.take(1)
            v |= (b & 127) << shift
            if b < 128:
                require(v < 1 << 32)
                return v
        raise ValueError('invalid ULEB128')

    def count(self):
        n = self.uint()
        require(n <= min(65536, self.end-self.pos))
        return range(n)


def fh4(pe, info, start=0, continuations=None, actions=None):
    c = Cursor(pe, info)
    flags = c.take(1)
    require(not flags & 128)
    if flags & 4:
        c.uint()
    entries = set()
    if flags & 8:
        u = Cursor(pe, c.take(4))
        for _ in u.count():
            mode = u.uint() & 3
            if mode == 3:
                action = u.take(4)
                entries.add(action)
                if actions is not None:
                    actions.add(action)
            elif mode:
                # Direct destructor, often shared by thousands of unrelated functions.
                action = u.take(4)
                if actions is not None:
                    actions.add(action)
                u.uint()
    if flags & 16:
        t = Cursor(pe, c.take(4))
        for _ in t.count():
            low, high, last = t.uint(), t.uint(), t.uint()
            require(low <= high <= last)
            a = Cursor(pe, t.take(4))
            for _ in a.count():
                header = a.take(1)
                require(header < 48)
                if header & 1:
                    a.uint()
                if header & 2:
                    a.take(4)
                if header & 4:
                    a.uint()
                entries.add(a.take(4))
                for _ in range(header >> 4):
                    dest = a.take(4) if header & 8 else start+a.uint()
                    if continuations is not None:
                        continuations.add(dest)
    ip = c.take(4)
    if flags & 2:
        s = Cursor(pe, ip)
        for _ in s.count():
            entries.add(s.take(4))
            pe.span(s.take(4), 1)
    elif ip:
        pe.span(ip, 1)
    if flags & 1:
        c.uint()
    return Handler('fh4', tuple(sorted(entries)), bool(flags & 1))


def fh3(pe, info):
    magic, states, unwind, tries, blocks = pe.fields('5I', info)
    require(0x19930520 <= (magic & 0x1fffffff) <= 0x19930522)
    require(max(states, tries) <= 65536)
    entries, catches = set(), set()
    for j in range(states):
        action = pe.word(unwind+8*j+4)
        if action:
            entries.add(action)
    for j in range(tries):
        count, array = pe.fields('II', blocks+20*j+12)
        require(count <= 65536)
        for k in range(count):
            catches.add(pe.word(array+20*k+12))
    return Handler('fh3', tuple(sorted(entries | catches)), catches=tuple(sorted(catches)))


def resumes(pe, catch):
    """An FH3 catch funclet returns its continuation as LEA RAX. No table names it."""
    info = InstructionInfoFactory()
    end = pe.unwind[catch].end if catch in pe.unwind else catch
    target = None
    for i in Decoder(64, pe.buf[catch:end], ip=pe.base+catch):
        if i.flow_control in (Flow.RETURN, Flow.UNCONDITIONAL_BRANCH):
            if target is not None:
                yield target-pe.base
            target = None
        elif name(i) == 'lea' and i.is_ip_rel_memory_operand and i.op0_register == R.RAX:
            target = i.memory_displacement if pe.executable(i.memory_displacement) else None
        elif writes(info, i, R.RAX):
            target = None


def lsda(pe, start, data):
    """MinGW __gxx_personality_seh0, omitted LPStart, ULEB128 call sites."""
    c = Cursor(pe, data)
    require(c.take(1) == 255)
    if c.take(1) != 255:
        offset = c.uleb()
        require(c.pos+offset <= c.end)
    require(c.take(1) == 1)
    length = c.uleb()
    require(length <= min(1 << 20, c.end-c.pos))
    c.end = c.pos+length
    entries = set()
    while c.pos < c.end:
        begin, length, pad = c.uleb(), c.uleb(), c.uleb()
        c.uleb()
        require(begin+length <= pe.unwind[start].end-start)
        if pad:
            entries.add(start+pad)
    return Handler('gcc_lsda', tuple(sorted(entries)))


def parse(pe, start, data):
    h = pe.unwind[start].handler
    value = pe.word(data)
    # GS-only handler prolog loads DispatcherContext.HandlerData at +38h.
    if pe.buf[h:h+8] == bytes.fromhex('4883ec284d8b4138'):
        return Handler('gs_cookie_only', gs=True)
    gs = pe.buf[h:h+9] == bytes.fromhex('488bc4488958084889')
    if value & 255 == 255:
        return lsda(pe, start, data)
    if value < 4096:
        entries = set()
        for j in range(value):
            lo, hi, filter_rva, target = pe.fields('4I', data+4+16*j)
            require(lo < hi and pe.executable(pe.base+lo) and pe.executable(pe.base+hi-1))
            if filter_rva > 1:
                entries.add(filter_rva)
            if target:
                entries.add(target)
        return Handler('c_scope_table', tuple(sorted(entries)), gs=gs)
    require(any(s.start <= value < s.end and not s.flags & 0x20000000 for s in pe.sections))
    info = fh3(pe, value) if pe.word(value) & 0x1fffffff in range(0x19930520, 0x19930523) else fh4(pe, value)
    return Handler(info.kind, info.entries, info.catch, gs, info.catches)


def attach(pe, records):
    pe.handlers, pe.landings = {}, defaultdict(set)
    claims = defaultdict(set)
    for a, data in records.items():
        try:
            h = parse(pe, a, data)
            require(all(pe.executable(pe.base+x) for x in h.entries))
        except ValueError:
            pe.handlers[a] = Handler('unknown')
            continue
        pe.handlers[a] = h
        if h.catch:
            continue
        for x in h.entries:
            if x in pe.owners:
                if pe.owners[x] != a:
                    claims[pe.owners[x]].add(a)
            elif a <= x < pe.unwind[a].end:
                pe.landings[a].add(x)
    # Never fold a shared cleanup routine or a cyclic ownership claim.
    parents = {x: next(iter(v)) for x, v in claims.items() if len(v) == 1}
    for a, root in pe.owners.items():
        seen = set()
        while root in parents and root not in seen:
            seen.add(root)
            root = parents[root]
        if root not in seen:
            pe.owners[a] = root
    # Execution resumes inside the function that owns the try block.
    starts = sorted(pe.owners)
    for a, h in pe.handlers.items():
        for x in {x for catch in h.catches for x in resumes(pe, catch)}:
            part = starts[bisect_right(starts, x)-1]
            if x < pe.unwind[part].end and pe.owners[part] == pe.owners[a]:
                pe.landings[a].add(x)
    pe.funclets = sum(a != owner and not pe.unwind[a].chain for a, owner in pe.owners.items())
