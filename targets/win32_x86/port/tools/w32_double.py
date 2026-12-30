"""Run straight x87 code of a fast function on host doubles.
Nearest existing: w32_fast emits one runtime call per x87 instruction. Those
calls remain as the other branch, for control words and register contents that
runtime/xb_x87_double.h does not take.

A run holds no label, jump, call or access that can fault. It names every
register it touches by its distance from the top on entry, so the stack is
resolved here. An operand that does not fit leaves through W_BAIL before its
own instruction has had any effect.
"""
from collections import Counter
import re

from w32_access import closing

HEADER = '#include "../../x86_core/runtime/xb_x87_double.h"'
X87 = re.compile(r"\bxb_f(?!n_)\w+\(")
KNOWN = re.compile(r"\bxb_(fld32|fld64|fldst|fldc|fild|fst32|fst64|fstst|fpop|fxch|fchs|fabs|fsqrt|"
                   r"fop_st|fop_m32|fop_m64|fop_int|fcom_st|fcom_m32|fcom_m64|fcom_int|fnstsw)(?:_dead)?\(")
STOP = re.compile(r"goto|return|while|switch|@|W_TICK|w_thread|\bpc\b|mm[x_]|c->(?:st|f[a-z])|(?:xb_(?!f)|w_)\w+\(c\b")
OP = {"XB_FADD": "+", "XB_FSUB": "-", "XB_FMUL": "*", "XB_FDIV": "/", "XB_FSUBR": "r-", "XB_FDIVR": "r/"}
LIMIT = 900
CC, C1 = "XF_CC", "XF_C1"


class Unsupported(Exception):
    pass


class Value:
    """A double in SSA form: 0, or 2**low <= |v| < 2**(high+1)."""
    __slots__ = ("name", "low", "high", "zero")

    def __init__(self, name, low, high, zero=True):
        self.name, self.low, self.high, self.zero = name, low, high, zero


def split(text):
    """Top-level arguments of a call."""
    out, depth, start = [], 0, 0
    for i, ch in enumerate(text):
        depth += (ch == "(") - (ch == ")")
        if ch == "," and not depth:
            out.append(text[start:i].strip())
            start = i+1
    return out + [text[start:].strip()]


class Run:
    def __init__(self):
        self.names, self.floats, self.words, self.longs = 0, [], [], []
        self.slots, self.entry = {}, {}
        self.top = self.low = 0
        self.high = 0       # registers st(0) to st(high-1) must hold a value on entry
        self.cc = None      # last comparison, not in c->fsw yet
        self.c1 = None      # C1 of the last instruction, "0" when clear
        self.work = 0

    def new(self, low, high, zero=True):
        self.names += 1
        return Value("d%d" % self.names, low, high, zero)

    def get(self, i):
        slot = self.top+i
        if slot not in self.slots:
            if slot < 0 or slot-self.low > 7:
                raise Unsupported("empty register")
            for s in range(self.high, slot+1):
                self.entry[s] = self.slots[s] = self.new(-200, 200)
            self.high = max(self.high, slot+1)
        if self.slots[slot] is None:
            raise Unsupported("empty register")
        return self.slots[slot]

    def put(self, i, v):
        self.get(i)
        self.slots[self.top+i] = v

    def push(self, v):
        self.top -= 1
        self.low = min(self.low, self.top)
        if max(self.high, 0)-self.low > 8:
            raise Unsupported("stack overflow")
        self.slots[self.top] = v

    def pop(self):
        self.get(0)
        self.slots[self.top] = None
        self.top += 1

    def flags(self):
        """Mask and value that bring c->fsw up to date."""
        mask = CC if self.cc else C1 if self.c1 else "0u"
        parts = ["xb_d_order(%s, %s)" % self.cc] if self.cc else []
        if self.c1 not in (None, "0"):
            parts.append(self.c1)
        return mask, "|".join(parts) or "0u"

    def span(self):
        return max(self.high, self.top, 0)-self.low

    def changed(self):
        return [(s, v) for s, v in sorted(self.slots.items())
                if s >= self.top and v is not None and v is not self.entry.get(s)]

    def leave(self, bail):
        """Early exit: everything as before this instruction."""
        values = self.changed()
        where = sum((s+8) << (4*i) for i, (s, _) in enumerate(values))
        # A register 8 above the entry top cannot occur, so no nibble is lost.
        if any(s < -8 or s > 7 for s, _ in values) or any(s == -8 for s, _ in values[-1:]):
            raise Unsupported("register range")
        array = ", ".join(v.name for _, v in values) or "0"
        shape = (self.top+8) | (self.low+8) << 4 | self.span() << 8
        return ("{ const double t[] = {%s}; xb_d_leave(c, 0x%xu, 0x%xu, %s, %s, t); %s }"
                % (array, shape, where, *self.flags(), bail))

    def finish(self):
        out = ["xb_d_put(c, %d, %s);" % (s, v.name) for s, v in self.changed()]
        mask, value = self.flags()
        if mask != "0u":
            out.append("xb_d_flags(c, %s, %s);" % (mask, value))
        if self.top or self.span():
            out.append("xb_d_top(c, %d, %d, %du);" % (self.top, self.low, self.span()))
        return " ".join(out)


class Step:
    """One guest instruction inside a run."""

    def __init__(self, run, text, bail):
        self.run, self.bail = run, bail
        self.exit = run.leave(bail)
        m = re.match(r"if \(", text)
        self.before = ""
        if m:  # the checks w32_fast put first
            end, _ = closing(text, m.end()-1)
            tail = re.match(r" (W_BAIL\(\d+u\)) ", text[end+1:])
            if not tail:
                raise Unsupported("conditional")
            self.before = text[:end+1] + " " + self.exit + " "
            text = text[end+1+tail.end():]
        if "W_BAIL" in text:
            raise Unsupported("second check")
        self.text = self.convert(text)

    def check(self, test):
        return "if (!%s) %s " % (test, self.exit)

    def load(self, kind, arg):
        """Code and value of a memory operand."""
        run = self.run
        if kind == "int":
            v = run.new(0, 31)
            return "%s = (double)(%s);" % (v.name, arg), v
        wide = kind == "64"
        names = run.longs if wide else run.words
        name = "%s%d" % ("q" if wide else "b", len(names)+1)
        names.append(name)
        v = run.new(-200, 200) if wide else run.new(-126, 127)
        return ("%s = %s; %s%s = xb_d_from%s(%s);" % (name, arg, self.check("xb_d_ok%s(%s)" % (kind, name)),
                v.name, "" if wide else "32", name)), v

    def near(self, v):
        """Test a value whose bounds have grown too wide."""
        test = self.check("xb_d_near(%s)" % v.name)
        v.low, v.high = max(v.low, -200), min(v.high, 200)
        return test

    def arith(self, op, a, b):
        run, code = self.run, ""
        run.work += 1
        if op[0] == "r":
            op, a, b = op[1:], b, a
        if op in "+-":
            low, high, zero = min(a.low, b.low)-53, max(a.high, b.high)+1, True
        elif op == "*":
            low, high, zero = a.low+b.low, a.high+b.high+1, a.zero or b.zero
        else:
            low, high, zero = a.low-b.high-1, a.high-b.low, a.zero
        if low < -LIMIT or high > LIMIT:
            for v in [a] if a is b else [a, b]:
                code += self.near(v)
            again, v = self.arith(op, a, b)
            run.work -= 1
            return code+again, v
        if op == "/" and b.zero:
            code += self.check("(%s != 0)" % b.name)
        z = run.new(low, high, zero)
        code += "%s = %s %s %s;" % (z.name, a.name, op, b.name)
        if op == "-":
            run.c1 = "xb_d_up_add(%s, -%s, %s)" % (a.name, b.name, z.name)
        else:
            run.c1 = "xb_d_up_%s(%s, %s, %s)" % ({"+": "add", "*": "mul", "/": "div"}[op], a.name, b.name, z.name)
        return code, z

    def convert(self, text):
        out, at = [], 0
        while True:
            m = KNOWN.search(text, at)
            if not m:
                rest = text[at:]
                if X87.search(rest):
                    raise Unsupported(rest)
                out.append(rest)
                return "".join(out)
            if X87.search(text[at:m.start()]):
                raise Unsupported(text)
            end, _ = closing(text, m.end()-1)
            args = split(text[m.end():end])[1:]
            out.append(text[at:m.start()])
            name = m[1]
            if name in ("fst32", "fst64", "fnstsw"):
                out.append(self.result(name))
                at = end+1
                continue
            if text[end+1:end+2] != ";":
                raise Unsupported(text)
            out.append(self.call(name, args))
            at = end+2

    def result(self, name):
        run = self.run
        if name == "fnstsw":
            mask, value = run.flags()
            if mask != "0u":
                self.before += "xb_d_flags(c, %s, %s); " % (mask, value)
            run.cc = run.c1 = None
            return "((c->fsw|(((c->ftop+%uu)&7)<<11))&0xffff)" % (run.top & 7)
        run.work += 1
        v = run.get(0)
        if name == "fst64":
            run.c1 = "0"
            return "xb_d_bits(%s)" % v.name
        f = "f%d" % (len(run.floats)+1)
        run.floats.append(f)
        self.before += "%s = (float)%s; " % (f, v.name)
        if v.low < -125 or v.high > 126:
            self.before += self.check("xb_d_fits32(%s, %s)" % (v.name, f))
        run.c1 = "xb_d_up_32(%s, %s)" % (v.name, f)
        return "xb_d_bits32(%s)" % f

    def call(self, name, args):
        run = self.run
        number = [int(a[:-1]) if re.fullmatch(r"\d+u", a) else None for a in args]
        if name == "fpop":
            run.pop()
            return ";"
        if name == "fstst":
            v = run.get(0)
            run.put(number[0], v)
            run.c1 = "0"
            return ";"
        if name == "fxch":
            a, b = run.get(0), run.get(number[0])
            run.put(0, b)
            run.put(number[0], a)
            run.c1 = "0"
            return ";"
        if name == "fldst":
            run.push(run.get(number[0]))
            run.c1 = "0"
            return ";"
        if name == "fldc":
            if number[0] not in (0, 6):
                raise Unsupported("constant")
            v = run.new(0, 0, number[0] == 6)
            run.push(v)
            run.c1 = "0"
            return "%s = %s;" % (v.name, "0.0" if v.zero else "1.0")
        if name in ("fld32", "fld64", "fild"):
            if name == "fild" and not args[0].startswith("(s32)"):
                raise Unsupported("64-bit integer")
            code, v = self.load({"fld32": "32", "fld64": "64"}.get(name, "int"), args[0])
            run.push(v)
            run.c1 = "0"
            return code
        if name in ("fchs", "fabs"):
            a = run.get(0)
            v = run.new(a.low, a.high, a.zero)
            run.put(0, v)
            run.c1 = "0"
            return "%s = %s(%s);" % (v.name, "-" if name == "fchs" else "fabs", a.name)
        if name == "fsqrt":
            a = run.get(0)
            v = run.new(a.low//2, a.high//2+1, a.zero)
            code = self.check("(%s >= 0)" % a.name)
            run.put(0, v)
            run.c1 = "xb_d_up_sqrt(%s, %s)" % (a.name, v.name)
            run.work += 1
            return code + "%s = sqrt(%s);" % (v.name, a.name)
        if name.startswith("fcom_"):
            code, b = "", None
            if name == "fcom_st":
                b = run.get(number[0])
            a = run.get(0)
            if b is None:
                code, b = self.load({"m32": "32", "m64": "64"}.get(name[5:], "int"), args[0])
            run.cc, run.c1 = (a.name, b.name), None
            run.work += 1
            return code or ";"
        op = OP[args[0]]
        if name == "fop_st":
            a, b = run.get(number[1]), run.get(number[2])
            code, v = self.arith(op, a, b)
            run.put(number[1], v)
            return code
        a = run.get(0)
        code, b = self.load({"m32": "32", "m64": "64"}.get(name[4:], "int"), args[1])
        more, v = self.arith(op, a, b)
        run.put(0, v)
        return code + " " + more


def prune(text, names):
    """Drop results that a later instruction popped or overwrote unread."""
    while True:
        count = Counter(re.findall(r"\bd\d+\b", text))
        dead = [n for n in names if count[n] == 1]
        if not dead:
            return text, [n for n in names if count[n]]
        names = [n for n in names if n not in dead]
        text = re.sub(r"\b(?:%s) = [^;]*; ?" % "|".join(dead), "", text)


def usable(text):
    return not STOP.search(text)


def convert(texts, ats):
    """The run in doubles, with its original beside it, or None. ats are the
    instruction numbers at which the precise form can take over."""
    run, body = Run(), []
    for text, at in zip(texts, ats):
        step = Step(run, text, "W_BAIL(%du)" % at)
        body.append(step.before+step.text)
    if run.work < 3:
        return None
    end = run.finish()
    empty = sum(1 << (8+s) for s in range(run.low, 0))
    fast = re.sub(r"(?<=[;{}]) ;", "", " ".join(body) + " " + end)
    entry = [v.name for _, v in sorted(run.entry.items())]
    fast, values = prune(fast, ["d%d" % i for i in range(1, run.names+1) if "d%d" % i not in entry])
    enter = " && ".join(["xb_d_ready(c, 0x%xu, 0x%xu)" % ((1 << run.high)-1, empty)] +
                        ["xb_d_take(c, %du, &%s)" % (s, v.name) for s, v in sorted(run.entry.items())])
    values = entry + values
    declare = "double %s;" % ", ".join(values) if values else ""
    for kind, group in (("float", run.floats), ("u32", run.words), ("u64", run.longs)):
        if group:
            declare += " %s %s;" % (kind, ", ".join(group))
    return "{ %s if (%s) { %s } else { %s } }" % (declare, enter, fast, " ".join(texts))


def runs(steps, texts, bail):
    """Replace every worthwhile run in texts and tell bail which instructions
    need an entry in the precise form. Returns how many runs there were."""
    done, i = 0, 0
    while i < len(texts):
        if not X87.search(texts[i]) or not usable(texts[i]):
            i += 1
            continue
        j = i
        while j < len(texts) and usable(texts[j]) and (j == i or not steps[j].labels):
            j += 1
        i, j = attempt(steps, texts, bail, i, j)
        done += j
    return done


def attempt(steps, texts, bail, i, j):
    """Convert texts[i:j], or the parts before and after what stops it."""
    last = j
    while last > i and not X87.search(texts[last-1]):
        last -= 1
    k = last
    while k > i:
        try:
            new = convert(texts[i:k], [s.at for s in steps[i:k]])
        except Unsupported:
            k = failing(texts, i, k)  # shorten the run
            continue
        if new:
            for at in re.findall(r"W_BAIL\((\d+)u\)", new):
                bail(int(at))
            texts[i] = new
            texts[i+1:k] = [";"]*(k-i-1)
            return k, 1
        break
    return max(k, i+1), 0


def failing(texts, i, k):
    """Index of the first instruction that a run from i cannot take."""
    run = Run()
    for n in range(i, k):
        try:
            Step(run, texts[n], "")
        except Unsupported:
            return n
    return k-1
