"""Decoding a Win32 image by flow, for find_starts.py: instructions reached from a start, jump tables, where code ends,
and a function's body and end. Split from find_starts.py, which holds the rules that decide what a start is.

Nearest existing: targets/xbox_x86/tools/census_starts.py Census.flow - the same walk, without byte index tables, calls
that do not return, or ends; it stays as it is because the Xbox function lists must not move.
"""
import bisect
import collections
import pathlib
import struct
import sys
HERE = pathlib.Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parents[1] / "x86_core" / "translator")]
from x86core.inline import position  # noqa: E402
from evidence import Tables, switch_hint  # noqa: E402
from x86core.decode import Undecodable, decode  # noqa: E402

WEAK = ("pointer", "imm", "tail", "api-store", "registration", "argument-block", "callback-field", "dispatch-pair", "named-gap")
TABLE_MAX, TABLE_NEAR = 4096, 0x8000

class Flow:
    named_gaps = False  # callbacks.named
    def __init__(self, buf, base, sections, entry, relocs=()):
        self.relocs, self.literals = frozenset(relocs), set()
        self.buf, self.base, self.entry = bytes(buf), base, entry
        self.sections = tuple(sections)
        self.crossed, self.terminal_ends = set(), set()
        self.code = sorted((s["va"], s["va"] + s["rawsize"]) for s in self.sections if s["code"])
        self.t = Tables(self.buf, base, lambda a: self.sec(a) is not None, self.sections)
        self.ins, self.cov = {}, bytearray(len(buf))   # cov 1: an instruction starts here, 2: inside one, 3: a table
        self.ev = collections.defaultdict(set)         # start -> its evidence
        self.cand = {}                                 # candidate -> why
        self.imms = collections.defaultdict(set)       # data or code address named by an instruction -> its places
        self.dispatches, self.proven_tables = set(), {}
        self.tables, self.refused = {}, collections.Counter()
        self.roots = collections.defaultdict(set)      # function -> its catch blocks and SEH handlers
        self.parts = {}                                # catch block, SEH filter or handler -> (kind, its function)
        self.jump_tables = collections.defaultdict(set)  # indirect jump -> its word table and byte table
        self.known, self.order = set(), []

    def sec(self, a):
        for lo, hi in self.code:
            if lo <= a < hi:
                return lo, hi
        return None

    def _table(self, a, op, bound, bytes_at, spans):
        """Entries of jmp [reg*4 + table]: words that point into the jump's section, at most what the compare before
        it allows (through a byte index table when one is used); without a bound, near ones up to a known start."""
        scaled = bound and len(op) == 6 and op[1] is not None and op[2] is None and self.sec(op[4])
        if not scaled and (op[0] != "m" or op[1] is not None or op[2] is None or op[3] != 4):
            return ()
        if a in self.proven_tables:
            targets, extents = self.proven_tables[a]
            spans.extend(extents)
            return targets
        s, out, off = self.sec(a), [], op[4] - self.base
        if bound and bytes_at is not None and 0 <= bytes_at - self.base <= len(self.buf) - bound:
            o = bytes_at - self.base
            spans.append((bytes_at, bound))
            bound = max(self.buf[o:o + bound]) + 1
        while len(out) < (bound or TABLE_MAX) and 0 <= off <= len(self.buf) - 4:
            v = struct.unpack_from("<I", self.buf, off)[0]
            if not s[0] <= v < s[1] or (not bound and (abs(v - a) > TABLE_NEAR or v in self.ev)):
                break
            out.append(v)
            off += 4
        if out:
            spans.append((op[4], 4 * len(out)))
        return tuple(out)

    def _decode(self, a, path=None):
        """(size, kind, target, addresses it names); None when the bytes are no instruction. Kinds as in the Xbox
        census: n plain, c direct call, C indirect call, j jump, J indirect jump, b conditional, r return, x stop."""
        try:
            i = decode(self.buf, a - self.base, a)
        except (Undecodable, IndexError, struct.error):
            return None
        if path is not None and i.mn != "jmp":
            path.append(i)
        mn, ops = i.mn, i.ops
        if i.stop:
            return i.size, "x", None, ()
        if mn is None:
            return i.size, "n", None, ()
        if mn in ("push", "mov", "cmp"):
            o = ops[-1]
            if o[0] == "i" and o[2] == 32 and self.base <= o[1] < self.base + len(self.buf):
                return i.size, "n", None, (o[1],)
        elif mn == "ret":
            return i.size, "r", None, ()
        elif mn in ("call", "jmp"):
            if ops[0][0] == "j":
                if mn == "call" and getattr(self, "eh_imports", None):
                    from winx86 import terminal
                    if terminal.terminal(self, ops[0][1], a+i.size):
                        self.terminal_ends.add(a+i.size)
                return i.size, "c" if mn == "call" else "j", ops[0][1], ()
            return i.size, "C" if mn == "call" else "J", ops[0], ()
        elif (mn[0] == "j" or mn.startswith("loop")) and ops and ops[0][0] == "j":
            return i.size, "b", ops[0][1], ()
        return i.size, "n", None, ()

    def no_return_here(self, e):
        """After a call that ends at e: whether the code stops there (the callee does not come back)."""
        o = e - self.base
        if e in self.terminal_ends or e in self.ev or self.buf[o] == 0xCC:
            return True
        n = -e % 16
        return n >= 2 and self.buf[o:o + n] == b"\x90" * n

    def flow(self, seed, sure):
        """Decode everything reached from seed. An unsure seed is all or nothing. Returns (reason or None, calls)."""
        crossed, tables = set(), {}
        new, calls, imms, work, bad = {}, set(), [], [seed], None
        while work and not (bad and not sure):
            a = work.pop()
            path = collections.deque(maxlen=16)
            while a not in self.ins and a not in new:
                s = self.sec(a)
                d = self._decode(a, path) if s else None
                if d is None or a + d[0] > s[1]:
                    bad = "flow leaves the code" if not s else "bytes that are no instruction"
                    break
                o = a - self.base
                if any(self.cov[o:o + d[0]]):
                    if not self.cov[o]:
                        crossed.update(range(a + 1, a + d[0]))
                    bad = "overlaps decoded instructions"
                    break
                size, kind, t, named = d
                if not sure and b"\xff\x25" in self.buf[o+1:o+size+1]:
                    for pos in range(o+1, min(o+size, len(self.buf)-5)):
                        if (self.buf.startswith(b"\xff\x25", pos)
                                and struct.unpack_from("<I", self.buf, pos+2)[0] in getattr(self, "eh_imports", ())):
                            return "overlaps an import thunk", ()
                if kind == "c" and self.sec(t) == s and position(self.buf, self.base, a + size, t):
                    tables[a] = [(a + size, t - a - size)]
                    kind, t = "J", (t,)
                elif kind == "J":
                    op, spans = t, []
                    t = self._table(a, t, *switch_hint(t, path, TABLE_MAX), spans)
                    if (len(op) == 6 and op[1] is None and op[2] is not None and op[3] == 4
                            and (not t or self.t.in_data(op[4]))):
                        self.dispatches.add(a)
                    if t:
                        tables[a] = spans
                new[a] = (size, kind, t)
                imms += [(v, a) for v in named]
                if kind == "c":
                    if self.sec(t):
                        calls.add(t)
                    elif not sure:
                        bad = "a call out of the code"
                        break
                if kind == "b":
                    work.append(t)
                elif kind == "J":
                    work.extend(t)
                elif kind == "j":
                    path.clear()
                    a = t
                    continue
                if kind in "rxJ" or (kind in "cC" and self.no_return_here(a + size)):
                    break
                a += size
        if bad and not sure:
            return bad, ()
        if not sure and any(x+k in new for x, (n, _, _) in new.items() for k in range(1, n)):
            return "overlap within speculative walk", ()
        self.crossed.update(crossed)
        for a, d in new.items():
            o = a - self.base
            if not any(self.cov[o:o + d[0]]):
                self.ins[a] = d
                if a in tables:
                    for start, length in tables[a]:
                        self.tables[start] = max(length, self.tables.get(start, 0))
                        self.jump_tables[a].add(start)
                self.cov[o] = 1
                self.cov[o + 1:o + d[0]] = b"\x02" * (d[0] - 1)
        for v, a in imms:
            self.imms[v].add(a)
        return None, calls

    def add(self, seeds, why, called="call"):
        """Take sure starts and everything they call."""
        work = [(a, why) for a in seeds]
        while work:
            a, w = work.pop()
            if self.sec(a) is None:
                continue
            if a in self.parts and w == "call":  # a finally block its own function calls
                continue
            if self.cov[a - self.base] in (2, 3):
                self.refused["%s into the middle of an instruction" % w] += 1
                continue
            known = a in self.ev and not self.ev[a] <= set(WEAK)
            self.ev[a].add(w)
            self.cand.pop(a, None)
            if known:
                continue
            work += [(t, called) for t in self.flow(a, True)[1]]

    def after_end(self, a):
        """Whether a follows the end of code: the section's start, or at most 15 bytes (padding, whatever is in it)
        after an instruction that does not fall through or after a jump table, or plain padding."""
        lo = self.sec(a)[0]
        o = a - self.base
        if a == lo:
            return True
        k = 1
        while k <= 16 and a - k >= lo and not self.cov[o - k]:
            k += 1
        if k <= 16 and (k == 1 or a % 16 == 0):
            if self.cov[o - k] == 3:
                return True
            p = a - k
            while self.cov[p - self.base] == 2:
                p -= 1
            d = self.ins.get(p)
            return d is not None and (d[1] in "rjJx" or (d[1] in "cC" and self.no_return_here(p + d[0])))
        return self.buf[o - 1] == 0xCC or self.buf[o - 2:o] == b"\x90\x90" or (a % 16 == 0 and self.buf[o - 1] in
                                                                               (0x90, 0xC3))

    def padding(self, a):
        o = a - self.base
        return self.buf[o] == 0xcc and (o > 0 and self.buf[o-1] == 0xcc or self.buf[o+1:o+2] == b"\xcc")

    def _embedded(self, a):
        """A complete instruction from a padded entry can cross even an
        aligned, independently decodable address in its operand."""
        if self.cov[a - self.base]:
            return self.cov[a - self.base] != 1
        for p in range((a - 1) & ~15, max(a - 1024, self.sec(a)[0] - 1), -16):
            o = p - self.base
            if o < 2 or self.buf[o-2:o] != b"\xcc\xcc" or self.buf[o] == 0xcc:
                continue
            while p < a:
                d = self._decode(p)
                if not d:
                    break
                if p + d[0] > a:
                    return True
                if d[1] not in "ncCb":
                    break
                p += d[0]
        return False

    def _crossings(self, weak):
        """Resume truncated paths from accepted edges without speculative coverage."""
        seen = set()
        for a, (n, kind, target) in self.ins.items():
            if kind in "nbC" or (kind == "c" and not self.no_return_here(a + n)):
                if a + n not in self.ins:
                    seen.add(a + n)
            if kind in "jb" and target not in self.ins:
                seen.add(target)
        # Bridge a short non-padding prefix after RET only if it crosses the weak slot.
        for v in weak.intersection(self.slots):
            p = v - 1
            while v - p <= 15 and p >= self.base and not self.cov[p-self.base]:
                p -= 1
            if p < self.base or not 1 < v - p <= 15 or self.buf[p+1-self.base] in (0, 0x90, 0xcc):
                continue
            end = p + 1
            while p > self.base and self.cov[p-self.base] == 2:
                p -= 1
            if p in self.ins and self.ins[p][1] == "r":
                while end < v:
                    d = self._decode(end)
                    if not d or d[1] not in "ncC":
                        break
                    end += d[0]
                if end > v:
                    yield v
        work = list(seen)
        while work:
            a = work.pop()
            if not self.sec(a) or self.cov[a-self.base] == 3:
                continue
            d = self._decode(a)
            if d is None:
                continue
            n, kind, target, _ = d
            for v in range(a + 1, a + n):
                if v in weak:
                    yield v
            if kind in "nbcC" and not (kind in "cC" and self.no_return_here(a + n)):
                if a + n not in self.ins and a + n not in seen:
                    seen.add(a + n)
                    work.append(a + n)
            if kind in "jb" and target not in self.ins and target not in seen:
                seen.add(target)
                work.append(target)

    def conflicts(self):
        """Only an accepted dispatch can displace an earlier weak entry."""
        bad = self.crossed | self.literals
        for base, length in self.tables.items():
            bad.update(range(base, base + length))
        weak = {*WEAK, "vtable"}
        proposed = {a for a, e in self.ev.items() if e <= weak}
        return bad.intersection(proposed) | set(self._crossings(proposed))

    def mark_tables(self):
        for a, n in self.tables.items():
            o = a - self.base
            if self.sec(a) and not any(self.cov[o:o + n]):
                self.cov[o:o + n] = b"\x03" * n

    def reached(self):
        """{address: the places that fall, branch or switch into it} and {address: the jumps to it}."""
        into, jumps = collections.defaultdict(list), collections.defaultdict(list)
        for a, (size, kind, t) in self.ins.items():
            if kind == "b":
                into[t].append(a)
            elif kind == "J":
                for x in t:
                    into[x].append(a)
            elif kind == "j":
                jumps[t].append(a)
            if kind in "nbC" or (kind == "c" and not self.no_return_here(a + size)):
                into[a + size].append(a)
        return into, jumps

    def body(self, f):
        """(addresses of f's instructions, end): what f and its catch and SEH blocks reach without entering another
        start. The end is that of the contiguous body: code and tables from f up to the next start."""
        seen, work = set(), [f, *self.roots.get(f, ())]
        end, nxt = f, self._next(f)
        while work:
            a = work.pop()
            while a not in seen and a in self.ins and (a == f or a not in self.known):
                seen.add(a)
                size, kind, t = self.ins[a]
                if f <= a < nxt:
                    end = max(end, a + size)
                if kind == "b":
                    work.append(t)
                elif kind == "J":
                    work.extend(t)
                    for x in self.jump_tables.get(a, ()):
                        if f < x < nxt:
                            end = max(end, x + self.tables[x])
                elif kind == "j":
                    a = t
                    continue
                if kind in "rxJ" or (kind in "cC" and self.no_return_here(a + size)):
                    break
                a += size
        return seen, min(end, nxt)

    def _next(self, f):
        k = bisect.bisect_right(self.order, f)
        return self.order[k] if k < len(self.order) else self.sec(f)[1]

    def callback_stores(self):
        """Only proven API code writing an immediate function pointer can sponsor a gap."""
        sites = set()
        for a, evidence in self.ev.items():
            if evidence.intersection(("export", "entry", "tls")):
                sites.update(self._own(a))
        for v, refs in self.imms.items():
            if (not refs.isdisjoint(sites) and self.sec(v) and v not in self.ev
                    and v not in self.rejected and not self._embedded(v)):
                for a in refs & sites:
                    i = decode(self.buf, a - self.base, a)
                    if i.mn == "mov" and i.ops[0][0] == "m" and i.ops[1] == ("i", v, 32):
                        yield v
                        break

    def pointer_words(self):
        from inline_data import string_cells
        words = dict(self.t.words())
        for p in string_cells(self, words):
            words.pop(p, None)
        for _, spans in self.proven_tables.values():
            for base, size in spans:
                for cell in range(base & ~3, base + size, 4):
                    words.pop(cell, None)
        return words

    def replay_ends(self, pointers):
        # Replay missing pointer boundaries only after a successful gap walk.
        missing = pointers - self.replay - self.rejected - self.ev.keys()
        return self.eligible(missing.intersection(self.words.values()))

    def eligible(self, stores):
        possible = stores & self.cand.keys()
        if not possible:
            return set()
        into, _ = self.reached()
        return {a for a in possible if a in self.ins and self.after_end(a)
                and a not in self.parts and a not in self.inner and not self.padding(a)
                and (a not in into or set(into[a]) <= self._own(a))}

    def index(self):
        self.known = (set(self.ev) | set(self.cand)) - set(self.parts)
        self.order = sorted(self.known)
