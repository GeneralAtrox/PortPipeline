"""Prove groups of guest memory accesses with one page check each.
Nearest existing: w32_tables.checked_access tests every access by itself.

Registers hold linear forms over symbols inside a straight-line run, so two
accesses with the same symbols differ by a constant whatever moved between
them. A failed check enters the precise form before anything has happened.
"""
import re

from w32_flow import GPR, WRITTEN

SPAN = 4096
CALL = re.compile(r"\b(rd|wr|W_RD|W_WR)(8|16|32|64)\(")
TERM = re.compile(r"(?:(%s)(?: \* (\d+)u)?|0x([0-9a-f]+)u|(\d+)u)" % "|".join(GPR))


def closing(text, start):
    """Index of the parenthesis closing the one at start, and its first
    top-level comma."""
    depth, comma = 0, None
    for i in range(start, len(text)):
        if text[i] == "(":
            depth += 1
        elif text[i] == ")":
            depth -= 1
            if not depth:
                return i, comma
        elif text[i] == "," and depth == 1 and comma is None:
            comma = i
    raise ValueError("unbalanced " + text)


def linear(text):
    """{register: scale} and constant of an address, or None."""
    terms, constant = {}, 0
    for part in re.split(r" (?=[-+] )", text):
        negative = part.startswith("- ")
        m = TERM.fullmatch(part.removeprefix("+ ").removeprefix("- "))
        if not m or (negative and m[1]):
            return None
        if m[1]:
            terms[m[1]] = terms.get(m[1], 0) + int(m[2] or 1)
        else:
            value = int(m[3], 16) if m[3] else int(m[4])
            constant += -value if negative else value
    return terms, constant & 0xffffffff


class Access:
    __slots__ = ("write", "size", "terms", "constant", "key", "at")


def accesses(text):
    """Every access of a statement, or None if one needs the precise path:
    its address is not linear, or a register in it has already changed."""
    found, start = [], 0
    while True:
        m = CALL.search(text, start)
        if not m:
            return found
        end, comma = closing(text, m.end()-1)
        write = m[1] in ("wr", "W_WR")
        address = linear(text[m.end():comma if write else end])
        if address is None:
            return None
        a = Access()
        a.write, a.size, (a.terms, a.constant) = write, int(m[2])//8, address
        before = max(text.rfind(ch, 0, m.start()) for ch in ";{}")+1
        if any(w[1] in a.terms for w in WRITTEN.finditer(text[:before])):
            return None
        found.append(a)
        start = m.end()


def signed(value):
    value &= 0xffffffff
    return value-(1 << 32) if value >> 31 else value


class Forms:
    """Register values of one straight-line run."""

    def __init__(self):
        self.fresh, self.value = 0, {}

    def get(self, reg):
        if reg not in self.value:
            self.fresh += 1
            self.value[reg] = {self.fresh: 1}, 0
        return self.value[reg]

    def form(self, terms, constant):
        out = {}
        for reg, scale in terms.items():
            symbols, base = self.get(reg)
            constant += base*scale
            for s, n in symbols.items():
                out[s] = out.get(s, 0) + n*scale
        return out, constant & 0xffffffff

    def step(self, text):
        """Apply a statement's register writes."""
        changes = {}
        for m in WRITTEN.finditer(text):
            reg = m[1]
            if reg not in GPR:
                continue
            rest = text[m.end():]
            adjust = re.match(r" ([-+])= (\d+)u;", rest)
            assign = re.match(r" = ([^;=]+);", rest)
            value = None
            old = changes.get(reg) or self.get(reg)
            if reg in changes or "if (" in text:
                value = None
            elif adjust:
                value = old[0], old[1] + (int(adjust[2]) if adjust[1] == "+" else -int(adjust[2]))
            elif assign:
                source = assign[1]
                if source == "r":
                    alu = re.search(r"u32 a = (\w+)(?:, b = (0x[0-9a-f]+)u)?; u32 r = a ([-+]) (?:b|1u);", text)
                    if alu and alu[1] in GPR and (alu[2] or " 1u;" in alu[0]):
                        by = int(alu[2] or "1", 16)
                        source = "%s %s 0x%xu" % (alu[1], alu[3], by)
                address = linear(source)
                if address and not any(r in changes for r in address[0]):
                    value = self.form(*address)
            changes[reg] = value
        for reg, value in changes.items():
            self.fresh += 1
            self.value[reg] = value or ({self.fresh: 1}, 0)


def analyse(run):
    """Accesses per statement of a run, with the symbols they depend on."""
    forms, out = Forms(), []
    for text in run:
        found = accesses(text) or []
        for a in found:
            symbols, a.at = forms.form(a.terms, a.constant)
            a.key = tuple(sorted(symbols.items()))
        forms.step(text)
        out.append(found)
    return out


def spell(terms, constant):
    """The guest address as 32-bit arithmetic."""
    parts = [r if n == 1 else f"{r}*{n}u" for r, n in terms.items()]
    if constant or not parts:
        parts.append("0x%xu" % (constant & 0xffffffff))
    return " + ".join(parts)


class Coverage:
    """What the checks emitted so far in a run already prove."""

    def __init__(self, found):
        self.found, self.known, self.pages = found, {}, set()

    def checks(self, i):
        """Conditions that must hold before statement i starts."""
        out = []
        for a in self.found[i]:
            if not a.key:
                page = a.at >> 12
                if (a.at & 4095)+a.size > 4096:
                    out.append("w_range(0x%xu,%du,%d)" % (a.at, a.size, a.write))
                elif (page, a.write) not in self.pages:
                    self.pages.add((page, a.write))
                    out.append("W_PAGE(0x%xu,%s)" % (page, "W_W1" if a.write else "W_R1"))
                continue
            if any(lo <= signed(a.at-origin) and signed(a.at-origin)+a.size <= hi and write >= a.write
                   for origin, lo, hi, write in self.known.get(a.key, ())):
                continue
            lo, hi, write = 0, a.size, a.write
            for later in self.found[i:]:
                for b in later:
                    if b.key != a.key:
                        continue
                    at = signed(b.at-a.at)
                    if max(hi, at+b.size)-min(lo, at) <= SPAN:
                        lo, hi, write = min(lo, at), max(hi, at+b.size), write or b.write
            self.known.setdefault(a.key, []).append((a.at, lo, hi, write))
            out.append("%s(%s,%du)" % ("W_WRITE" if write else "W_READ", spell(a.terms, a.constant+lo), hi-lo))
        return out


def pointer(terms, constant):
    """Host address of a checked access. Pages below 64 KiB never map, so a
    short offset from one register cannot have wrapped."""
    if not terms:
        return "ram+0x%xu" % constant
    if len(terms) == 1 and next(iter(terms.values())) == 1 and abs(signed(constant)) < 65536:
        reg, = terms
        offset = signed(constant)
        return f"ram+(size_t){reg}" + (f"{offset:+d}" if offset else "")
    return "ram+(u32)(%s)" % spell(terms, constant)


def direct(text):
    """Replace the checked calls of a statement by plain host accesses."""
    start = 0
    while True:
        m = CALL.search(text, start)
        if not m:
            return text
        end, comma = closing(text, m.end()-1)
        write = m[1] in ("wr", "W_WR")
        where = pointer(*linear(text[m.end():comma if write else end]))
        name = "w_%s%s(%s" % ("put" if write else "get", m[2], where)
        text = text[:m.start()] + name + text[comma if write else end:]
        start = m.start()+len(name)
