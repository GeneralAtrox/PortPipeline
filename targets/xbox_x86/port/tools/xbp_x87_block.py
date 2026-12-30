"""Lower long, straight x87 expressions to guarded binary64 locals.

The judge's C stays untouched. Only accept the exact load/store, register
copy and arithmetic forms below. Branches, calls, labels and even a change
of addressing mode end the region. Fall back to the original instructions
before any side effects on unusual inputs, aliasing or an unsupported CW.
"""
import re
from pathlib import Path

import xbp_packed
from xbp_nativise import poll_loops

REG = r"e(?:[abcd]x|[sd]i|[bs]p)"
ADDRESS = re.compile(rf"({REG})(?: \+ (0x[0-9a-f]+)u)?")
MIN_OPS = 3


class Block:
    def __init__(self):
        self.code = []
        self.ranges = {}
        self.words = {}
        self.operands = {}
        self.writes = {}
        self.regs = {}
        self.st = {}
        self.depth = self.ops = 0
        self.c1 = "0u"
        self.test = None
        self.cc = None
        self.last_compare = False

    def temp(self, kind, expression):
        name = f"v{len(self.code)}"
        self.code.append(f"{kind} {name} = {expression};")
        return name

    def address(self, text):
        if re.fullmatch(r"0x[0-9a-f]+u", text):
            self.ranges.setdefault(text, []).append(0)
            return text, 0
        m = ADDRESS.fullmatch(text)
        if not m or m[1] in self.regs:
            raise ValueError
        off = int(m[2] or "0", 16)
        if off >= 1 << 31:
            off -= 1 << 32
        if off % 4 or abs(off) > 4096:
            raise ValueError
        self.ranges.setdefault(m[1], []).append(off)
        return m[1], off

    def load(self, text):
        key = self.address(text)
        if key not in self.words:
            self.words[key] = self.temp("u32", f"xbp_block_read({text})")
        return self.words[key]

    def store(self, text, word):
        key = self.address(text)
        self.words[key] = word
        self.writes[key] = text, word

    def operand(self, text):
        word = self.load(text)
        if word not in self.operands:
            self.operands[word] = self.temp("double", f"xbp_block_input({word}, &bad)")
        return self.operands[word], -149, 128

    def read(self, index):
        if index >= self.depth:
            raise ValueError
        return self.st[self.depth - index]

    def arithmetic(self, op, dst, rhs):
        x, lo, hi = self.read(dst)
        y, yl, yh = rhs
        if op == "MUL":
            symbol, lo, hi = "*", lo + yl, hi + yh
        elif op in ("DIV", "DIVR"):
            if op == "DIVR":
                x, y, lo, hi, yl, yh = y, x, yl, yh, lo, hi
            # A nonzero numerator has magnitude at least 2**lo. Reserve
            # a full significand below the smallest possible quotient.
            symbol, lo, hi = "/", lo - yh - 53, hi - yl + 1
            self.code.append(f"bad |= {y} == 0;")
            y = f"({y} == 0 ? 1.0 : {y})"
        else:
            symbol, lo, hi = "+" if op == "ADD" else "-", min(lo, yl), max(hi, yh) + 1
            if op == "SUBR":
                x, y = y, x
        # The value is a multiple of 2**lo and at most 2**hi in
        # magnitude. No binary64 underflow or overflow, even on cancellation.
        if lo < -1022 or hi > 1023:
            raise ValueError
        self.st[self.depth - dst] = self.temp("double", f"pc24 ? xbp_block_round({x}, {y}, {x} {symbol} {y}, &bad) : {x} {symbol} {y}"), lo, hi
        self.ops += 1
        self.c1 = None
        if symbol in ("+", "-"):
            z = self.st[self.depth - dst][0]
            self.c1 = f"xbp_block_c1({x}, {symbol}{y}, {z})"

    def append(self, line):
        instr = re.fullmatch(r"    /\* [0-9a-f]{8} \w+ \*/ (.+)", line)
        if not instr:
            raise ValueError
        body = instr[1]
        # TEST only produces flags. Capture its source at the instruction,
        # and publish flags with the rest of the deferred writes.
        if m := re.fullmatch(rf"\{{ u32 a = ({REG}), b = \1; u32 r = a & b; cf = 0; of = 0; "
                             r"zf = \(u32\)\(r == 0\); sf = \(r >> 31\) & 1u; pf = xb_par\(r\); \}", body):
            self.test = body.replace(m[1], self.regs.get(m[1], m[1]))
            return
        if m := re.fullmatch(rf"({REG}) = rd32\((.+)\);", body):
            self.regs[m[1]] = self.load(m[2])
            return
        if m := re.fullmatch(rf"wr32\((.+), ({REG})\);", body):
            self.store(m[1], self.regs.get(m[2], m[2]))
            return
        if "eax" in self.regs and re.fullmatch(
                r"\{ u32 a = \(\(eax >> 8\) & 0xffu\), b = 0x[0-9a-f]{1,2}u; u32 r = a & b; cf = 0; of = 0; "
                r"zf = \(u32\)\(r == 0\); sf = \(r >> 7\) & 1u; pf = xb_par\(r\); \}", body):
            self.test = body.replace("eax", self.regs["eax"])
            return
        pop = body.endswith(" xb_fpop(c);")
        body = body.removesuffix(" xb_fpop(c);")
        self.c1 = "0u"
        if m := re.fullmatch(r"xb_fld32\(c, rd32\((.+)\)\);", body):
            v = self.operand(m[1])
            self.depth += 1
            self.st[self.depth] = v
        elif m := re.fullmatch(r"xb_fldst\(c, ([0-7])u\);", body):
            v = self.read(int(m[1]))
            self.depth += 1
            self.st[self.depth] = v
        elif m := re.fullmatch(r"xb_fstst\(c, ([0-7])u\);", body):
            self.read(int(m[1]))
            self.st[self.depth - int(m[1])] = self.read(0)
        elif m := re.fullmatch(r"xb_fldc\(c, ([06])u\);", body):
            self.depth += 1
            self.st[self.depth] = ("1.0" if m[1] == "0" else "0.0", 0, 1)
        elif m := re.fullmatch(r"xb_fxch\(c, ([0-7])u\);", body):
            i = int(m[1])
            self.st[self.depth], self.st[self.depth - i] = self.read(i), self.read(0)
        elif m := re.fullmatch(r"xb_fild\(c, \(s32\)rd32\((.+)\)\);", body):
            self.depth += 1
            self.st[self.depth] = self.temp("double", f"(s32){self.load(m[1])}"), 0, 32
        elif m := re.fullmatch(r"xb_fcom_(?:st\(c, ([0-7])u, [01]u|m32\(c, rd32\((.+)\))\);", body):
            a = self.read(0)[0]
            b = (self.read(int(m[1])) if m[1] else self.operand(m[2]))[0]
            self.cc = self.temp("u32", f"{a} == {b} ? XF_C3 : {a} < {b} ? XF_C0 : 0u")
            self.ops += 1
        elif body == "eax = (eax & 0xffff0000u) | (xb_fnstsw(c));" and self.cc:
            if not self.last_compare:
                raise ValueError
            prev = self.regs.get("eax", "eax")
            self.regs["eax"] = self.temp("u32", f"({prev} & 0xffff0000u) | ((c->fsw & ~XF_CC) | {self.cc} | "
                                        f"(((c->ftop - {self.depth}u) & 7u) << 11))")
        elif body == "xb_fabs(c);":
            x, lo, hi = self.read(0)
            self.st[self.depth] = self.temp("double", f"fabs({x})"), lo, hi
        elif body == "xb_fchs(c);":
            x, lo, hi = self.read(0)
            self.st[self.depth] = self.temp("double", f"-{x}"), lo, hi
        elif m := re.fullmatch(r"wr32\((.+), xb_fst32\(c\)\);", body):
            x = self.read(0)[0]
            self.store(m[1], self.temp("u32", f"xbp_block_store({x}, &bad)"))
            self.c1 = f"(fabs((float){x}) > fabs({x}) ? XF_C1 : 0u)"
        elif m := re.fullmatch(r"xb_fop_st\(c, XB_F(ADD|SUBR?|MUL|DIVR?), ([0-7])u, ([0-7])u\);", body):
            self.arithmetic(m[1], int(m[2]), self.read(int(m[3])))
        elif m := re.fullmatch(r"xb_fop_m32\(c, XB_F(ADD|SUBR?|MUL|DIVR?), rd32\((.+)\)\);", body):
            self.arithmetic(m[1], 0, self.operand(m[2]))
        else:
            raise ValueError
        self.last_compare = body.startswith("xb_fcom_")
        if self.depth > 8:
            raise ValueError
        self.depth -= pop

    def render(self, original):
        # Read-only intervals may overlap. Within one interval all offsets
        # differ by whole words, so a store forwards to exactly one key.
        checks = [f"xbp_block_free(c, {max(self.st)}u)", "((c->fcw & 0xf3fu) == 0x23fu || pc24)",
                  "(c->fsw & XF_PE)", "(_mm_getcsr() & 0xffc0u) == 0x1f80u"]
        if self.c1.startswith("xbp_block_c1"):
            checks.append("!pc24")
        spans = []
        written = {reg for reg, _ in self.writes}
        for reg, offsets in self.ranges.items():
            start = f"({reg} + 0x{min(offsets) & 0xffffffff:x}u)"
            size = max(offsets) - min(offsets) + 4
            checks.append(f"xbp_block_span({start}, {size}u)")
            for prev, n, other in spans:
                if reg in written or other in written:
                    checks.append(f"({start} + {size}u <= {prev} || {prev} + {n}u <= {start})")
            spans.append((start, size, reg))
        lines = ["    {", "        int committed = 0, pc24 = (c->fcw & 0xf3fu) == 0x3fu;", "        if (" + " &&\n            ".join(checks) + ") {",
                 "            u32 bad = 0;"]
        lines.extend("            " + line for line in self.code)
        # A later store to the same word can supersede a temporary before
        # commit. Keep the conversion and its exceptional-input guard.
        outputs = [word for _, word in self.writes.values()] + list(self.regs.values())
        outputs += [x for x, _, _ in self.st.values()] + [self.test or "", self.c1, self.cc or ""]
        uses = set(re.findall(r"\bv\d+\b", " ".join(outputs + [s.split(" = ", 1)[-1] for s in self.code])))
        for name in re.findall(r"^(?:u32|double) (v\d+) =", "\n".join(self.code), re.M):
            if name not in uses:
                lines.append(f"            (void){name};")
        lines.append("            if (!bad) {")
        for addr, word in self.writes.values():
            lines.append(f"                xbp_block_write({addr}, {word});")
        if self.test:
            lines.append("                " + self.test)
        for reg, word in self.regs.items():
            lines.append(f"                {reg} = {word};")
        for i, (x, _, _) in self.st.items():
            lines.append(f"                c->st[(c->ftop - {i}u) & 7u] = xbp_block_ext({x});")
        for i in range(1, self.depth + 1):
            lines.append(f"                c->fempty &= ~(1u << ((c->ftop - {i}u) & 7u));")
        if self.cc:
            lines.append(f"                c->fsw = (c->fsw & ~XF_CC) | {self.cc};")
        # Avoid expanding hundreds of inline arithmetic helpers in the cold
        # branch. This also bounds MSVC's optimizer working set on large units.
        macros = sorted(set(re.findall(r"\bxb_f\w+(?=\()", "\n".join(original))))
        lines += [f"                c->ftop = (c->ftop - {self.depth}u) & 7u;",
                  f"                c->fsw = (c->fsw & ~XF_C1) | {self.c1};",
                  "                committed = 1;", "            }", "        }", "        if (!committed) {",
                  *(f'#pragma push_macro("{name}")\n#undef {name}' for name in macros),
                  *original, *(f'#pragma pop_macro("{name}")' for name in macros), "        }", "    }"]
        return lines


def rewrite(text):
    if text.count("xb_fop_") + text.count("xb_fcom_") < MIN_OPS:
        return text
    lines = text.splitlines()
    result = []
    i = 0
    while i < len(lines):
        if not re.search(r"xb_f(?:ld32|ild|ldc)\(", lines[i]):
            result.append(lines[i])
            i += 1
            continue
        block = Block()
        end = i
        for j in range(i, min(len(lines), i + 320)):
            try:
                block.append(lines[j])
            except ValueError:
                break
            if block.ops >= MIN_OPS and block.c1 is not None:
                end = j + 1
        if end == i:
            result.append(lines[i])
            i += 1
            continue
        # Rebuild only the accepted prefix. A rejected instruction may already
        # have allocated temporaries or partially advanced the stack.
        block = Block()
        for line in lines[i:end]:
            block.append(line)
        result.extend(block.render(lines[i:end]))
        i = end
    if result == lines:
        return text
    return '#include "xbp_x87_block.h"\n' + "\n".join(result) + "\n"


INLINE_LIMIT = 1024 * 1024


def optimize(text):
    text = xbp_packed.rewrite(poll_loops(rewrite(text)))
    # Only adjacent instructions in the same basic block. No status read,
    # call, label or exceptional side exit may intervene.
    return re.sub(r"(?m)^(    /\* [0-9a-f]{8} \w+ \*/ )xb_fop_(st|m32)(?=\(c, [^\n]+\n"
                  r"    /\* [0-9a-f]{8} \w+ \*/ xb_f(?:op_st|op_m32|chs|abs|ldst|ldc|xch|com_st)\(c\b)",
                  r"\1xb_fop_noc1_\2", text)


def sources(inputs, eligible, out):
    """Specialize straight-line kernels. Keep the raw C reusable."""
    out.mkdir(parents=True, exist_ok=True)
    runtime = Path(__file__).resolve().parents[1] / "runtime"
    headers = {h: (runtime / h).stat().st_mtime for h in ("xbp_packed.h", "xbp_x87_pair.h")}
    result = []
    for source in inputs:
        path = out / source.name
        if source.name in eligible:
            text = source.read_text(encoding="utf-8")
            optimized = optimize(text)
            if text != optimized:
                if (not path.exists() or path.read_text(encoding="utf-8") != optimized
                        or any(h in optimized and path.stat().st_mtime < stamp for h, stamp in headers.items())):
                    path.write_text(optimized, encoding="utf-8")
                result.append(path)
                continue
        if path.exists():
            path.unlink()
            (out.parent / "obj" / f"{source.stem}.obj").unlink(missing_ok=True)
        result.append(source)
    return result
