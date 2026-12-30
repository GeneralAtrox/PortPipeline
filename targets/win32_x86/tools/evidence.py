"""What a Win32 image's own tables say about its functions: RTTI vtables, C++ exception tables (FuncInfo: unwind
funclets and catch blocks) and SEH scope tables. Each reads documented compiler structures out of the loaded image;
nothing depends on a game. Visual C++ 5 to 7.1 layouts (FuncInfo magic 0x19930520 to 0x19930522).

Nearest existing: targets/xbox_x86/tools/census_starts.py pointers() - runs of code pointers without knowing what
table holds them; the Xbox census needs no exception tables.
"""
import struct

FUNCINFO = (0x19930520, 0x19930521, 0x19930522)


def switch_hint(op, path, limit):
    """Trace the dispatch selector to an unsigned fallthrough check.
    These local bounds guide discovery only. Translation checks all incoming edges.
    """
    from x86core import ranges
    from x86core.jtable import _effect

    guarded = ranges.guarded_bound(op, list(reversed(path)))
    if guarded and guarded[0] <= limit:
        return guarded[0], None
    if len(op) != 6 or op[1] is not None or op[2] is None or op[3] != 4:
        return None, None
    from x86core.narrow import narrow
    chain = list(reversed(path))[:8]
    if proof := narrow(op, chain):
        if 0 < proof[0] <= limit:
            return proof[0], None
    for size, proof in ((6, ranges.spill_bound), (4, ranges.biased_bound)):
        if len(chain) >= size:
            result = proof(op, chain[:size])
            if result and 0 < result[0] <= limit:
                return result
    track, remap, guard, high = ("r", op[2], 32), None, None, None
    for i in chain:
        mn, ops = i.mn, i.ops
        if mn == "and" and ops[0] == track and ops[1][0] == "i" and not guard and not high:
            n = ops[1][1] + 1
            if 0 < n <= limit:
                return n, remap
            break
        if mn in ("ja", "jae") and guard is None:
            if i.addr < ops[0][1] <= chain[0].addr + chain[0].size:
                break
            guard = mn
        elif mn == "cmp" and guard and ops[0] == track and ops[1][0] == "i":
            n = ops[1][1] + (guard == "ja")
            if 0 < n <= limit and (high is None or (high == track and n <= 256)):
                return n, remap
            break
        elif mn == "xor" and not guard and high and ops == (high, high) and high != track:
            high = None
        elif mn in ("mov", "movzx", "lea", "push", "pop", "nop"):
            if high and _effect(i, high[1]) != "keep":
                break
            if track[1] == 4:
                break
            if _effect(i, track[1]) == "keep":
                continue
            if mn == "mov" and ops[0] == track and ops[1][0] == "r":
                track = ops[1]
                continue
            if mn not in ("mov", "movzx") or guard or remap is not None:
                break
            d, m = ops
            if len(m) != 6 or m[5] != 8 or m[1] is None or m[2] is not None:
                break
            if d != track:
                if d != ("r", track[1], 8) or d[1] >= 4:
                    break
                high = track
            remap, track = m[4], ("r", m[1], 32)
        else:
            break
    return None, None


class Tables:
    def __init__(self, buf, base, is_code, sections):
        self.buf, self.base, self.is_code = buf, base, is_code
        self.data = [(s["va"], s["va"] + s["rawsize"]) for s in sections if not s["code"] and s["rawsize"]]

    def u32(self, a):
        o = a - self.base
        return struct.unpack_from("<I", self.buf, o)[0] if 0 <= o <= len(self.buf) - 4 else None

    def in_data(self, a):
        return any(lo <= a < hi for lo, hi in self.data)

    def span(self, p, size):
        return any(lo <= p <= hi - size for lo, hi in self.data)

    def inline_unwind(self, p, refs):
        """Unwind-only FuncInfo in merged .text. Require the stub, complete
        preceding map, descending states and at least one action."""
        if p & 3 or self.u32(p) != 0x19930520 or not self.is_code(p+27):
            return ()
        count, table = self.u32(p+4), self.u32(p+8)
        if (not 0 < count <= 4096 or table+8*count != p or not self.is_code(table)
                or any(self.u32(p+k) for k in (12, 16, 20, 24))):
            return ()
        if not any(self.is_code(a+9) and self.buf[a-self.base:a-self.base+6:5] == b"\xb8\xe9"
                   and self.is_code((a+10+self.u32(a+6)) & 0xffffffff) for a in refs):
            return ()
        actions = []
        for k in range(count):
            to, action = self.u32(table+8*k), self.u32(table+8*k+4)
            if (to != 0xffffffff and to >= k) or (action and not self.is_code(action)):
                return ()
            if action:
                actions.append(action)
        return actions

    def deleting_destructor(self, p, relocs):
        """A relocated inline vftable points at a scalar deleting destructor
        which installs that very table on *this, optionally frees this,
        returns this and pops the flags argument."""
        if p & 3 or p not in relocs:
            return None
        fn = self.u32(p)
        if not fn or fn+10 not in relocs or not self.is_code(fn) or not self.is_code(fn+28):
            return None
        o = fn-self.base
        if (self.buf[o:o+10] == bytes.fromhex("f644240401568bf1c706") and self.u32(fn+10) == p
                and self.buf[o+14:o+18] == bytes.fromhex("740756e8")
                and self.is_code((fn+22+self.u32(fn+18)) & 0xffffffff)
                and self.buf[o+22:o+29] == bytes.fromhex("598bc65ec20400")):
            return fn

    def directinput(self, p):
        """Three consecutive DirectInput objects with matching GUIDs and type fields."""
        if p & 3 or not self.is_code(p + 47) or self.u32(p + 4) != 0:
            return False
        axis = bytes.fromhex("e0026da3f3c9cf11bfc7444553540000")
        key = bytes.fromhex("208272553cd3cf11bfc7444553540000")
        stride = self.u32(p + 20)
        if stride not in (1, 4):
            return False
        for k in range(3):
            guid, offset, kind, flags = struct.unpack_from("<4I", self.buf, p-self.base+16*k)
            if offset != k*stride or not self.span(guid, 16):
                return False
            value = self.buf[guid-self.base:guid-self.base+16]
            if stride == 1:
                if value != key or kind != 0x8000000c + 256*k or flags:
                    return False
            elif (value != bytes([axis[0]+k]) + axis[1:] or kind & 0x7fffffff != 0xffff03
                  or flags not in (0, 256)):
                return False
        return True

    def words(self):
        """(address, word) of every aligned data word that is a code address."""
        for lo, hi in self.data:
            lo = lo + 3 & ~3
            n = (hi - lo) // 4
            for k, v in enumerate(struct.unpack_from("<%dI" % n, self.buf, lo - self.base)):
                if self.is_code(v):
                    yield lo + 4 * k, v

    def string(self, p):
        if not self.in_data(p):
            return False
        o = p - self.base
        end = self.buf.find(b"\0", o, o + 256)
        return end > o and self.in_data(end + self.base) and all(32 <= c < 127 for c in self.buf[o:end])

    def pairs(self, p):
        out = []
        while self.in_data(p) and self.in_data(p + 7):
            name, target = self.u32(p), self.u32(p+4)
            if not name:
                return out if not target and len(out) >= 2 else ()
            if not self.string(name) or not self.is_code(target):
                break
            out.append(target)
            p += 8
        return ()

    def _is_col(self, p):
        """p is an RTTI complete object locator: signature 0 and a type descriptor whose name starts with .?A"""
        if not self.in_data(p) or self.u32(p) != 0:
            return False
        td = self.u32(p + 12)
        o = (td or 0) - self.base + 8
        return bool(td) and self.in_data(td) and self.buf[o:o + 3] == b".?A"

    def vtables(self, words):
        """{vtable address: [slot targets]} of every class with RTTI: the word before a vtable points to its locator.
        A vtable ends at the first word that is no code address, or where another table's locator word stands."""
        out, known = {}, {}
        for a in words:
            if a - 4 in words or a in known:
                continue
            col = self.u32(a - 4)
            if col is None or not self._is_col(col):
                continue
            slots = []
            while a + 4 * len(slots) in words:
                slots.append(words[a + 4 * len(slots)])
            out[a] = slots
        return out

    @staticmethod
    def slots(vtables):
        """Retain every (table, slot VA) behind a proposed function, including aliases."""
        sources = {}
        for base, targets in vtables.items():
            for k, target in enumerate(targets):
                sources.setdefault(target, []).append((base, base + 4 * k))
        return sources

    def funcinfo(self, p):
        """(unwind funclets, catch blocks) of a C++ FuncInfo at p, or None when p is not one."""
        if not self.in_data(p) or ((self.u32(p) or 0) & 0x1fffffff) not in FUNCINFO:
            return None
        from winx86.cxx import records
        if record := records(self, p):
            return ([a for _, a in record["actions"] if a], [h[3] for h in record["handlers"]])
        # Legacy layouts still provide roots for refusal and diagnostics.
        nst, unw, ntry, tries = (self.u32(p + 4 * k) or 0 for k in range(1, 5))
        if nst > 4096 or ntry > 1024:
            return None
        funclets, catches = [], []
        for k in range(nst):
            f = self.u32(unw + 8 * k + 4)
            if f and self.is_code(f):
                funclets.append(f)
        for k in range(ntry):
            n, h = self.u32(tries + 20 * k + 12) or 0, self.u32(tries + 20 * k + 16) or 0
            for j in range(min(n, max(0, (len(self.buf) + self.base - h) // 16)) if self.in_data(h) else 0):
                f = self.u32(h + 16 * j + 12)
                if f and self.is_code(f):
                    catches.append(f)
        return funclets, catches

    def scope_start(self, p, executable=False):
        """EH3 starts with -1. EH4 starts with two pairs of EBP-relative
        cookie offsets, then an enclosing level of -2. GS can be present."""
        if p & 3 or not (self.span(p, 12) or executable and self.is_code(p) and self.is_code(p+11)):
            return None
        first = self.u32(p)
        if first == 0xffffffff:
            return p, first
        if self.u32(p + 16) == 0xfffffffe and self.in_data(p + 27):
            if first == 0xfffffffe or (first is not None and first >= 0x80000000):
                return p + 16, 0xfffffffe
        return None

    def callback_array(self, p):
        """A following indexed callback table can mimic scope level zero.
        Three rows of three code pointers and CALL [reg+slot] consumers
        at all three slot offsets distinguish it from a valid scope."""
        if not self.span(p, 48):
            return False
        for i in range(3):
            if self.u32(p+16*i) != i or not all(self.is_code(self.u32(p+16*i+k)) for k in (4, 8, 12)):
                return False
        for offset in (4, 8, 12):
            operand = struct.pack("<I", p+offset)
            if not any(b"\xff" + bytes([0x90+r]) + operand in self.buf for r in (0, 1, 2, 3, 5, 6, 7)):
                return False
        return True

    def scopetable(self, p, lo, hi, *, boundaries=(), executable=False, errors=None):
        """{code: "filter" or "handler"} of an SEH scope table at p whose code lies in lo..hi (the function that names
        it), or None. Entries are {enclosing level, filter or 0, handler}; the first enclosing level is -1 (-2 in the later
        form, after a 16-byte cookie header), and a level only names an earlier entry."""
        start = self.scope_start(p, executable)
        if not start:
            return None
        p, top = start
        out, k = {}, 0
        while k < 256:
            at = p + 12*k
            if k and any(at + off in boundaries for off in (0, 4, 8)):
                break
            if not (self.span(at, 12) or executable and self.is_code(at) and self.is_code(at+11)):
                break
            level, filt, handler = (self.u32(at + 4 * j) for j in range(3))
            if not (level == top or level < k) or (k and level == 0 and self.callback_array(at)):
                break
            if (not lo <= handler < hi or not self.is_code(handler)
                    or filt and not (lo <= filt < hi and self.is_code(filt))):
                if errors is not None and (not k or filt and lo <= handler < hi and self.is_code(handler)):
                    errors.append((at, filt, handler))
                break
            if filt == handler or out.get(filt) == "handler" or out.get(handler) == "filter":
                break
            if filt:
                out[filt] = "filter"
            out[handler] = "handler"
            k += 1
        return out or None


def _consumer(g, ins):
    """Follow a relocated immediate until it escapes to a call or a store.
    Disallow data reads through the value, clobbers and pushed continuations."""
    from x86core.decode import decode
    from x86core.jtable import _effect
    reg = ins.ops[0] if ins.mn == "mov" else None
    if reg and reg[0] == "m":
        return "store"
    at = ins.addr + ins.size
    for _ in range(16):
        if at not in g.ins:
            break
        i = decode(g.buf, at - g.base, at)
        at += i.size
        if reg and reg[1] == 6 and i.mn == "movs":
            return "copy"
        if i.mn == "call" or (reg and i.mn == "jmp" and i.ops[0][0] == "j"):
            return "argument" if ins.ops[-1][1] != at else None
        if g.ins[i.addr][1] != "n":
            break
        if not reg:
            if i.mn in ("pop", "leave", "popad"):
                break
            continue
        if any(isinstance(o, tuple) and o[0] == "m" and reg[1] in o[1:3] for o in i.ops):
            break
        if i.mn == "mov" and i.ops[0][0] == "m" and i.ops[1] == reg:
            return "store"
        if _effect(i, reg[1]) != "keep":
            break


def _descriptor(g, v):
    """Copied {header, count, callbacks[count]} in executable storage.
    Require an exact REP MOVSD extent and relocation of every callback."""
    from x86core.decode import decode
    n = g.t.u32(v + 4)
    if not n or n > 256 or v + 8 + 4*n > g.sec(v)[1]:
        return ()
    cells = range(v + 8, v + 8 + 4*n, 4)
    if not all(p in g.relocs and g.sec(g.t.u32(p)) for p in cells):
        return ()
    from x86core.jtable import _effect
    for site in g.imms[v]:
        for addr in range(max(g.base, site - 32), site):
            if addr not in g.ins:
                continue
            i = decode(g.buf, addr - g.base, addr)
            if _effect(i, 1) != n + 2:
                continue
            p = addr + i.size
            while p in g.ins and p <= site + 32:
                i = decode(g.buf, p - g.base, p)
                if p > site and i.mn == "movs" and i.ops == (32, 0xf3):
                    return [g.t.u32(a) for a in cells]
                if (g.ins[p][1] != "n" or _effect(i, 1) != "keep"
                        or p == site and i.ops != (("r", 6, 32), ("i", v, 32))
                        or p > site and _effect(i, 6) != "keep"):
                    break
                p += i.size
    return ()


def sponsors(g):
    """Absolute call slots, relocated callback arguments and packed pointer records.
    No relocation alone makes inline bytes code. Exclude dispatch cells before
    promoting weak roots and revalidate conflicts after each discovery pass."""
    from x86core.decode import decode
    slots = {op[4] for _, kind, op in g.ins.values() if kind == "C" and op[:3] == ("m", None, None)}
    out = set()
    cells = {}
    if g.relocs:
        data = [(s["va"], s["va"] + s["rawsize"]) for s in g.sections
                if not s["code"] and s.get("flags", 0) & 0x80000000]
        cells = {p: g.t.u32(p) for p in g.relocs if any(lo <= p <= hi - 4 for lo, hi in data)
                 and g.sec(g.t.u32(p))}
    for v, refs in g.imms.items():
        if not g.sec(v):
            continue
        for a in refs:
            if a not in g.ins:
                continue
            i = decode(g.buf, a - g.base, a)
            if i.mn == "mov" and i.ops[0][:3] == ("m", None, None) and i.ops[0][4] in slots:
                out.add(v)
            if i.mn not in ("mov", "push") or a + i.size - 4 not in g.relocs:
                continue
            use = _consumer(g, i)
            if use == "copy":
                g.literals.add(v)
                out.update(_descriptor(g, v))
            elif use:
                out.add(v)
    for p, v in cells.items():
        if p in slots or any(p + n in cells for n in (-6, -4, 4, 6)):
            if not any(lo <= p < lo + size for lo, size in g.tables.items()):
                out.add(v)
    return out - g.literals
