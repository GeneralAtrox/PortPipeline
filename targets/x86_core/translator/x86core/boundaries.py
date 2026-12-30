"""Evidence against speculative function starts in mixed code/data sections.

Keep the source catalogue intact. Record rejected candidates in the port
overlay alongside the additions, with a reason independent of their own
translation result. Never resolve a conflict by dropping a direct entry.
"""
import re
import struct
from collections import defaultdict
from .decode import Undecodable, decode


def text_word(buf, off):
    """A would-be pointer wholly inside a string or containing its terminator."""
    ahead = buf[off:off + 4]
    if len(ahead) != 4:
        return False
    if re.fullmatch(rb"[ -~]{1,3}\x00+", ahead) and re.fullmatch(rb"[ -~]{8}", buf[off - 8:off]):
        return True
    return bool(re.fullmatch(rb"(?:[ -~]\x00){8}", buf[off - 8:off + 8]))


def _literal(buf, at):
    # A pointer can address a substring, or a short token in a packed list.
    left = max(0, at - 256)
    start = buf.rfind(b"\0", left, at) + 1
    end = buf.find(b"\0", at, at + 512)
    if end < at or start == end:
        return False
    # A section's first string can directly follow code or alignment bytes.
    if not start or not re.fullmatch(rb"[\x20-\x7e\r\n\t]*", buf[start:at]):
        start = at
    text = buf[start:end]
    if not re.fullmatch(rb"[\x20-\x7e\r\n\t]+", text):
        return False
    if len(text) >= 8 and (re.search(rb"[a-zA-Z]{3}", text) or text.startswith(b"\r\n")):
        return True
    # Short mnemonic and format strings are weak evidence in isolation.
    group = buf[max(0, start - 40):end + 41]
    return len(re.findall(rb"[\x20-\x7e]{3,}\x00", group)) >= 4


def _numeric(buf, at):
    # Aligned runs of monotonically changing float samples, repeated
    # word coefficients and small lookup indices in a code section.
    pos = at & ~3
    if pos < 32 or pos + 32 > len(buf):
        return False
    # A run of double-precision coefficients can look like byte instructions
    # ending in 3F. Require several consecutive, distinct, decreasing values.
    for off in range((at & ~7) - 40, (at & ~7) + 1, 8):
        if 0 <= off <= len(buf) - 48:
            coeffs = struct.unpack_from("<6d", buf, off)
            if all(1e-8 < b < a < 1e6 for a, b in zip(coeffs, coeffs[1:])):
                return True
    # Packed 16-bit lookup trees: repeated high-bit leaves alternating with
    # small offsets. Require several different duplicated leaves nearby.
    if 48 <= pos <= len(buf) - 48:
        tree = struct.unpack_from("<48H", buf, pos - 48)
        leaves = {a for a, b in zip(tree, tree[1:]) if a == b and a >= 0x8000}
        if (len(leaves) >= 5 and sum(0 < x < 32 for x in tree) >= 5
                and all(x < 0x800 or x >= 0x8000 for x in tree)):
            return True
    words = struct.unpack_from("<32H", buf, pos - 32)
    if len(set(words)) <= 3 or all(b == 0 or abs(a - b) <= 1 for a, b in zip(words, words[1:])):
        return True
    # Packed lookup records with repeated short headers and varying samples.
    pairs = list(zip(words, words[1:]))
    if any(0 < a < b <= 16 and pairs.count((a, b)) >= 4 for a, b in set(pairs)):
        return True
    masks = struct.unpack_from("<16I", buf, pos - 32)
    if masks[1] and all(b == 2 * a for a, b in zip(masks[1:], masks[2:])):
        return True
    nums = struct.unpack_from("<16f", buf, pos - 32)
    if not all(1e-8 <= abs(x) <= 1e6 for x in nums):
        return False
    return all(a < b for a, b in zip(nums, nums[1:])) or all(a > b for a, b in zip(nums, nums[1:]))


class Boundaries:
    def __init__(self, ws):
        self.ws = ws
        self.interior = bytearray(len(ws.buf))
        self.direct = {ws.info["entry"]}
        self.tables = []
        self.ends = set()
        self.guarded = set()
        self.callers = defaultdict(set)

    def observe(self, start, w):
        if w.blockers:
            return
        base = self.ws.base
        self.direct.update(w.calls)
        for t in w.calls:
            self.callers[t].add(start)
        self.direct.update(w.tails - set(w.falls.values()))
        last = w.insns[max(w.insns)]
        if last.mn in ("ret", "jmp"):
            self.ends.add(last.addr + last.size)
        self.guarded.update(w.table_sizes)
        for a, i in w.insns.items():
            if i.size > 1:
                self.interior[a - base + 1:a - base + i.size] = b"\1" * (i.size - 1)
            if i.mn == "jmp" and i.ops[0][0] == "j":
                end, dest = a + i.size, i.ops[0][1]
                # MSVC pads an aligned loop header with lea reg,[reg+0].
                if 3 <= dest - end <= 9 and dest in w.insns:
                    try:
                        pad = decode(self.ws.buf, end - base, end)
                    except (IndexError, Undecodable):
                        continue
                    # Some alignments finish a seven-byte LEA with MOV EDI,EDI.
                    suffix = self.ws.buf[end + pad.size - base:dest - base]
                    if (pad.mn == "lea" and end + pad.size <= dest and suffix in (b"", b"\x8b\xff")
                            and pad.ops[1][1:5] ==
                            (pad.ops[0][1], None, 1, 0)):
                        self.interior[end - base:dest - base] = b"\1" * (dest - end)
        for site, n in w.table_sizes.items():
            table = w.insns[site].ops[0][4]
            self.tables.append((table + 4 * w.table_first[site], table + 4 * n, start))
        self.tables.extend((lo, hi, start) for lo, hi in w.byte_tables.values())

    def gaps(self, functions):
        """Follow uncatalogued neighbours up to the next speculative pointer.

        A gap may hold multiple unreferenced bodies. Only trust complete,
        non-overlapping walks. Do not add speculative functions to the port.
        """
        import bisect
        from . import func
        ws = self.ws
        candidates = sorted(int(f["addr"], 16) for f in functions
                            if f.get("source") in ("data-entry", "lib-start", "pointer", "vtable"))
        visited = set()
        todo = list(self.ends) + [hi for _, hi, _ in self.tables]
        for a in candidates:
            off = a - ws.base
            # Padded entries and frame prologues give another synchronization
            # point when an earlier unreferenced body ends in shared code.
            prefix = ws.buf[max(0, off - 4096):off]
            for marker in (b"\x90\x90", b"\xcc\xcc", b"\x55\x8b\xec"):
                j = prefix.rfind(marker)
                if j >= 0:
                    todo.append(a - len(prefix) + j + (2 if len(marker) == 2 else 0))
        while todo:
            a = todo.pop()
            while ws.buf[a - ws.base:a - ws.base + 1] in (b"\x90", b"\xcc"):
                a += 1
            if a in visited or a in ws.functions:
                continue
            visited.add(a)
            k = bisect.bisect_left(candidates, a)
            if k == len(candidates) or candidates[k] > ws.limit(a) or candidates[k] - a > 16384:
                continue
            w = func.walk(ws, a)
            if w.blockers or not w.insns:
                continue
            last = w.insns[max(w.insns)]
            if last.mn in ("ret", "jmp") or last.addr in w.falls:
                n = len(self.tables)
                self.observe(a, w)
                todo.extend(hi for _, hi, _ in self.tables[n:])
                todo.append(last.addr + last.size)

    def rejected(self, functions):
        self.gaps(functions)
        after = set()
        for lo, hi, _ in self.tables:
            self.interior[lo - self.ws.base:hi - self.ws.base] = b"\2" * (hi - lo)
            while self.ws.buf[hi - self.ws.base:hi - self.ws.base + 1] in (b"\x90", b"\xcc"):
                hi += 1
            after.add(hi)
        out = {}
        for f in functions:
            a, source = int(f["addr"], 16), f.get("source")
            if a in self.direct or source in ("entry", "tailjmp"):
                continue
            at = a - self.ws.base
            if self.interior[at] == 2:
                out[a] = "switch data"
            elif source == "data-entry" and a in self.guarded:
                out[a] = "guarded dispatch"
            elif source == "code-imm" and self.ws.buf.startswith(b"\xff" * 8, at):
                # The disallowed FF /7 encoding repeated across two words.
                out[a] = "all-ones constant"
            elif self.interior[at] and a not in after and self._weak(a, source):
                out[a] = "instruction interior"
            elif source in ("data-entry", "pointer", "code-imm", "immediate", "call-target"):
                if _literal(self.ws.buf, at):
                    out[a] = "string data"
                elif _numeric(self.ws.buf, at):
                    out[a] = "numeric array"
        for a, owners in self.callers.items():
            # A spurious E8 inside an inline table can seed a phantom call
            # into a real instruction. Require evidence at both ends.
            if (a in self.ws.functions and self.ws.functions[a].get("source") == "call"
                    and self.interior[a - self.ws.base] == 1 and all(out.get(t) == "switch data" for t in owners)):
                out[a] = "call encoded in switch data"
        return out

    def _weak(self, a, source):
        """A conflicting gap decode cannot displace an independently identified entry."""
        at, buf = a - self.ws.base, self.ws.buf
        if source == "lib-start":
            # An E9-only signature can match a displacement inside a CALL.
            # Retain library bodies and every jump to a plausible destination.
            if buf[at] != 0xe9 or at + 5 > len(buf):
                return False
            target = a + 5 + struct.unpack_from("<i", buf, at + 1)[0]
            # An apparent cross-section jump may itself land in real code.
            # An x87 ModRM inside a complete decode followed by POP and RET
            # is part of the epilogue, even if the spurious E9 lands in code.
            epilogue = (0xd8 <= buf[at - 1] <= 0xdf and 0x58 <= buf[at + 1] <= 0x5f
                        and buf[at + 2] in (0xc2, 0xc3))
            return epilogue or self.ws.section(target & 0xffffffff) is None
        if source not in ("pointer", "vtable", "data-entry"):
            return False
        if buf[at - 2:at] in (b"\x90\x90", b"\xcc\xcc"):
            return False
        return not buf.startswith((b"\x55\x8b\xec", b"\x55\x89\xe5", b"\x64\xa1\0\0\0\0"), at)
