"""Recognition for xbp_native_math.py: straight stretches of a translated function run symbolically (x87 stack,
register bases, loads and stores) and matched against the shared maths library's routines (a 4x4 matrix product).

Nearest existing: xbp_native_x87.py classify/regions - finds x87 regions but keeps no symbolic values, so it cannot
say what a region computes."""
import re

REGS = ("eax", "ebx", "ecx", "edx", "esi", "edi", "ebp", "esp")
INS = re.compile(r"^    /\* ([0-9a-f]{8}) (\S+) \*/ (.*)$")
FUNC = re.compile(r"^void xb_fn_([0-9a-f]{8})\(XbCpu \*c\)\n\{\n(.*?)^\}\n", re.M | re.S)
LD = re.compile(r"^xb_fld32\(c, rd32\((.+)\)\);$")
MULM = re.compile(r"^xb_fop_m32\(c, XB_FMUL, rd32\((.+)\)\);$")
OPST = re.compile(r"^xb_fop_st\(c, XB_(FADD|FMUL), (\d)u, (\d)u\);( xb_fpop\(c\);)?$")
ST = re.compile(r"^wr(32)\((.+), xb_fst32\(c\)\);( xb_fpop\(c\);)?$")
FXCH = re.compile(r"^xb_fxch\(c, (\d)u\);$")
POP = re.compile(r"^xb_fpop\(c\);$")
ADDI = re.compile(r"^\{ u32 a = (e[a-z]{2}), b = 0x([0-9a-f]+)u; u32 r = a ([+-]) b;.* \1 = r; \}$")
MOVI = re.compile(r"^(e[a-z]{2}) = 0x([0-9a-f]+)u;$")
ADDEQ = re.compile(r"\b(e[a-z]{2}) ([+-])= (?:0x)?([0-9a-f]+)u;")
WRI = re.compile(r"\bwr(8|16|32)\(([^,]+), ")
SETS = re.compile(r"\b(%s)\s*[-+|&^*]?=(?!=)" % "|".join(REGS))
CALLS = re.compile(r"\b([A-Za-z_]\w*)\s*\(")
INT_OK = {"rd8", "rd16", "rd32", "wr8", "wr16", "wr32", "xb_par"}
ADDR = [(re.compile(r"^(e[a-z]{2})$"), lambda m: (m[1], 0)),
        (re.compile(r"^(e[a-z]{2}) \+ 0x([0-9a-f]+)u$"), lambda m: (m[1], int(m[2], 16))),
        (re.compile(r"^0x([0-9a-f]+)u$"), lambda m: ("K", int(m[1], 16)))]


class Reject(Exception):
    pass


def addr(expr, regs):
    """A guest address as (base, offset): base is a register's value at the stretch's top or "K" (a constant)."""
    for pat, f in ADDR:
        m = pat.match(expr.strip())
        if m:
            base, off = f(m)
            if base == "K":
                return ("K", off)
            if regs.get(base) is None:
                raise Reject("address from a register the stretch loaded")
            b, o = regs[base]
            return (b, (o + off) & 0xffffffff)
    raise Reject("address form " + expr)


def kind(code):
    """'x87', 'int' or None (ends a stretch)."""
    if any(p.match(code) for p in (LD, MULM, OPST, ST, FXCH, POP)):
        return "x87"
    if "goto" in code or "return" in code or "c->" in code or re.search(r"\bXB_|\bxb_f|\bxb_call", code):
        return None
    if any(n not in INT_OK for n in CALLS.findall(code)):
        return None
    return "int"


def runs(lines):
    """Straight runs of instruction lines: (start, end, [(line index, kind, code)])."""
    out, cur = [], []
    for i, line in enumerate(lines + [""]):
        if not line.strip():
            continue
        m = INS.match(line)
        k = kind(m[3]) if m else None
        if k:
            cur.append((i, k, m[3]))
        elif cur:
            out.append(cur)
            cur = []
    return out


def evaluate(items):
    """Run a stretch symbolically: loads, stores, final x87 slots and the last C1 writer."""
    regs = {r: (r, 0) for r in REGS}
    slots, top, depth = {}, 0, 0
    loads, stores, c1 = [], [], ("zero",)

    def st(i):
        if top + i not in slots or top + i >= 0:
            raise Reject("reads an x87 register the stretch did not load")
        return top + i
    for n, (i, k, code) in enumerate(items):
        if k == "int":
            for w, e in WRI.findall(code):
                stores.append((n, addr(e, regs), int(w) // 8, None))
            m, mi = ADDI.match(code), MOVI.match(code)
            if m and regs.get(m[1]) is not None:
                b, o = regs[m[1]]
                regs[m[1]] = (b, (o + (1 if m[3] == "+" else -1) * int(m[2], 16)) & 0xffffffff)
            elif mi:
                regs[mi[1]] = ("K", int(mi[2], 16))
            else:
                eq = {g[0]: g for g in ADDEQ.findall(code)}
                for r in SETS.findall(code):
                    g = eq.get(r)
                    if g and regs.get(r) is not None and g[2].isdigit() == ("0x" not in code.split(g[0], 1)[1][:6]):
                        b, o = regs[r]
                        v = int(g[2], 16) if "0x" in code.split(g[0], 1)[1][:6] else int(g[2])
                        regs[r] = (b, (o + (v if g[1] == "+" else -v)) & 0xffffffff)
                    else:
                        regs[r] = None
            continue
        if m := LD.match(code):
            a = addr(m[1], regs)
            loads.append((n, a))
            top -= 1
            depth = max(depth, -top)
            slots[top] = ("ld", a)
            c1 = ("zero",)
        elif m := MULM.match(code):
            a = addr(m[1], regs)
            loads.append((n, a))
            s = st(0)
            slots[s] = ("mul", slots[s], ("ld", a))
            c1 = ("zero",)  # a product of two binary32 values is exact: the x87 clears C1
        elif m := OPST.match(code):
            d, s = st(int(m[2])), st(int(m[3]))
            if m[1] != "FADD":
                raise Reject("register multiply")
            slots[d] = ("add", slots[d], slots[s])
            c1 = ("add",)
            if m[4]:
                top += 1
        elif m := ST.match(code):
            v = slots[st(0)]
            stores.append((n, addr(m[2], regs), 4, v))
            c1 = ("st", v)
            if m[3]:
                top += 1
        elif m := FXCH.match(code):
            a, b = st(0), st(int(m[1]))
            slots[a], slots[b] = slots[b], slots[a]
            c1 = ("zero",)
        else:
            st(0)
            top += 1
    if top != 0:
        raise Reject("x87 stack not balanced")
    return loads, stores, slots, depth, c1


def terms(v):
    if v[0] == "mul" and v[1][0] == "ld" and v[2][0] == "ld":
        return [(v[1][1], v[2][1])]
    if v[0] == "add" and v[2][0] == "mul":
        return terms(v[1]) + terms(v[2])
    raise Reject("not a left-to-right sum of products")


def match_mat4(stores):
    """The two matrices, the form and each stored element's (i, j) and term order, or Reject."""
    dots = [(n, terms(v)) for n, (_, _, _, v) in enumerate(stores) if v is not None]
    if len(dots) != 16 or any(len(t) != 4 for _, t in dots):
        raise Reject("not sixteen dot products of four terms")
    bases = sorted({a[0] for _, t in dots for p in t for a in p})
    if len(bases) != 2:
        raise Reject("operands not from two bases")
    for ab, sb in (bases, bases[::-1]):
        try:
            prods = [[p if p[0][0] == ab else (p[1], p[0]) for p in t] for _, t in dots]
            if any(p[0][0] != ab or p[1][0] != sb for t in prods for p in t):
                raise Reject("mixed")
            a0 = min(p[0][1] for t in prods for p in t)
            s0 = min(p[1][1] for t in prods for p in t)
            idx = [[(((p[0][1] - a0) & 0xffffffff) // 4, ((p[1][1] - s0) & 0xffffffff) // 4) for p in t] for t in prods]
            if any((p[0][1] - a0) % 4 or (p[1][1] - s0) % 4 for t in prods for p in t):
                raise Reject("unaligned")
            for form, js, ks in ((0, lambda s: s >> 2, lambda s: s & 3), (1, lambda s: s & 3, lambda s: s >> 2)):
                out, seen = [], set()
                for (n, _), t in zip(dots, idx):
                    i, j, order = {a >> 2 for a, _ in t}, {js(s) for _, s in t}, [a & 3 for a, _ in t]
                    if len(i) != 1 or len(j) != 1 or sorted(order) != [0, 1, 2, 3] or max(a for a, _ in t) > 15 \
                            or max(s for _, s in t) > 15 or any(ks(s) != (a & 3) for a, s in t):
                        break
                    ij = (i.pop(), j.pop())
                    if ij in seen:
                        break
                    seen.add(ij)
                    out.append((n, ij, order))
                else:
                    return (ab, a0), (sb, s0), form, out
        except Reject:
            continue
    raise Reject("the products do not form a 4x4 matrix product")


def alias(loads, stores):
    """(store base, load base, lo, hi): the stretch is answered natively only when store base - load base is outside
    every [lo, hi]. Raises Reject when a store hits a later load at fixed offsets."""
    gaps = {}
    for sn, (sb, so), w, _ in stores:
        for ln, (lb, lo) in loads:
            if ln <= sn:
                continue
            if sb == lb:
                d = (lo - so) & 0xffffffff
                if d < w or d > 0xfffffffc:
                    raise Reject("a store overlaps a later load")
                continue
            gaps.setdefault((sb, lb), set()).update(range(lo - so - w + 1, lo - so + 4))
    out = []
    for (sb, lb), ds in sorted(gaps.items()):
        ds = sorted(ds)
        start = prev = ds[0]
        for d in ds[1:] + [None]:
            if d is not None and d == prev + 1:
                prev = d
                continue
            out.append((sb, lb, start, prev))
            if d is not None:
                start = prev = d
    return out


def stretches(body):
    """Every recognised stretch of one function: (first line, last line, analysis)."""
    lines = body.split("\n")
    found = []
    for run in runs(lines):
        xs = [n for n, it in enumerate(run) if it[1] == "x87"]
        if len(xs) < 64:
            continue
        items = run[xs[0]:xs[-1] + 1]
        try:
            loads, stores, slots, depth, c1 = evaluate(items)
            amat, smat, form, elems = match_mat4(stores)
            gaps = alias(loads, stores)
        except Reject:
            continue
        if c1[0] == "add":
            continue
        found.append((items[0][0], items[-1][0], dict(items=items, stores=stores, slots=slots, depth=depth, c1=c1,
                                                       a=amat, s=smat, form=form, elems=elems, gaps=gaps)))
    return lines, found
