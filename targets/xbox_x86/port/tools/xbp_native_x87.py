"""Native x87 regions of the game's own functions (gen_xbox_x86.py --native-x87 off|on|check; game.json "native_x87";
XBP_NATIVE_X87=off|on|check|native at run time). Runs after x87_block, before the library pass.

Nearest existing: xbp_x87_block.py - lowers only straight blocks (no label, fxch, compare or loop) with guards of its
own; xbp_native_lib.py - whole library leaves matched by hash. This pass reuses xbp_native_lib.py's text rewrite and
xbp_nx.h's double model, and widens them from whole leaves to regions of any function.

A region is a run of a function's translated lines that holds at least MIN_X87 x87 instructions and nothing but
registers, guest memory, branches, backward jumps (ticks) and the x87 forms xbp_nx_ops.h answers: loads, stores,
arithmetic, fxch, ffree, fchs, fabs, compares, fnstsw, fcomi and fsqrt. No call, trap, SSE register, port or other
XbCpu access: a call ends the region (no callee summary is trusted). It is entered only at its first line: a label
inside it that is jumped to from outside starts a new region.

The function's text before x87_block is used (x87_block's helpers would end every region); a unit with no region keeps
its final text. Each region is written twice: a native copy and the translation, unchanged but for its own labels and
an exit stub on every jump out (xbp_nxr.h). Library routines (any address in lib/xdk_functions.tsv) are left to
xbp_native_lib.py. off returns the sources unchanged.

game.json "native_x87_functions" (hex addresses, picked from a profile) limits the pass to those functions: their units
alone change, so a build with the list rebuilds a handful of units instead of every unit with x87 work."""
import json
import re

import xbp_native_lib as nlib
from xbp_flow import GOTO, LABEL

MODES = {"off": 0, "on": 1, "check": 2}
MIN_X87 = 4
# Compile cost bound: /O2 with the forced-inline x87 headers grows faster than linearly with a unit's size, and the
# native, check and translated copies of each region roughly double a unit. Units above MAX_UNIT bytes stay plain.
MAX_UNIT = 64 * 1024
X87 = nlib.X87 + "|fcom_st|fcom_m32|fcom_m64|fcom_int|ftst|fcomi|fnstsw|fsqrt|fop_int"
X87_CALL = re.compile(r"\bxb_(?:%s)\(c\b" % X87)
SUBS = [s for s in nlib.SUBS if "XB_TICK" not in s[0].pattern and "fpop" not in s[0].pattern] + [
    (re.compile(r"\bxb_(%s)\(c\b" % X87), r"nx_\1(xnx_"),
    (re.compile(r"\bXB_TICK\(\)"), "NXR_TICK()"),
]
ALLOWED = {"if", "while", "for", "switch", "sizeof", "NXR_TICK", "xbp_mimg8", "xbp_mimg16", "xbp_mimg32", "xb_par",
           "xb_bsf", "xb_bsr"}
FUNC = re.compile(r"^void xb_fn_([0-9a-f]{8})\(XbCpu \*c\)\n\{\n(.*?)^\}\n", re.M | re.S)
ADDR = re.compile(r"^    /\* ([0-9a-f]{8}) ")
ENTER = "    XB_ENTER(c);"
# clang-cl ignores MSVC's 4102 and 4189 pragmas: the same two exceptions by its own names
CLANG_UNUSED = ("#ifdef __clang__\n" + "".join(f'#pragma clang diagnostic ignored "-Wunused-{w}"\n'
                                               for w in ("label", "variable", "but-set-variable")) + "#endif\n")


def parse(v):
    if v not in MODES:
        import argparse
        raise argparse.ArgumentTypeError("native-x87 is off, on or check")
    return v


def classify(line):
    """('label', name), ('ins', native text or None, x87 count) or ('other',)."""
    m = LABEL.match(line)
    if m and line[m.end():].strip() in ("", ";"):
        return ("label", m[1])
    if not line.startswith("    /* "):
        return ("other",)
    n = len(X87_CALL.findall(line))
    t = line
    for pat, rep in SUBS:
        t = pat.sub(rep, t)
    bad = {x for x in nlib.CALL.findall(t) if not x.startswith("nx_") and x not in ALLOWED}
    if bad or "c->" in t or re.search(r"\bXB_(?:SAVE|LOAD|ENTER|TICK)", t) or "return" in t:
        return ("ins", None, n)
    return ("ins", t, n)


def regions(lines, kinds):
    """Disjoint [s, e) line ranges that make regions."""
    targets = {}
    for i, line in enumerate(lines):
        for t in GOTO.findall(line):
            targets.setdefault(t, []).append(i)
    runs, s = [], None
    for i, k in enumerate(kinds + [("other",)]):
        ok = k[0] == "label" or (k[0] == "ins" and k[1] is not None)
        if ok and s is None:
            s = i
        elif not ok and s is not None:
            runs.append((s, i))
            s = None
    out, work = [], runs
    while work:
        s, e = work.pop()
        cut = next((p for p in range(s + 1, e) if kinds[p][0] == "label"
                    and any(not s <= g < e for g in targets.get(kinds[p][1], []))), None)
        if cut is not None:
            work += [(s, cut), (cut, e)]
            continue
        s, e = trim(lines, kinds, s, e)
        if sum(k[2] for k in kinds[s:e] if k[0] == "ins") >= MIN_X87:
            out.append((s, e))
    return sorted(out)


def trim(lines, kinds, s, e):
    """Drop the lines before the first and after the last x87 instruction, unless a jump there targets the rest."""
    x87 = [i for i in range(s, e) if kinds[i][0] == "ins" and kinds[i][2]]
    if not x87:
        return s, s
    a, b = x87[0], x87[-1] + 1
    def lab(lo, hi):
        return {kinds[i][1] for i in range(lo, hi) if kinds[i][0] == "label"}
    if any(t in lab(a, e) for i in range(s, a) for t in GOTO.findall(lines[i])):
        a = s
    if any(t in lab(a, b) for i in range(b, e) for t in GOTO.findall(lines[i])):
        b = e
    while b > a and kinds[b - 1][0] == "label":
        b -= 1
    return a, b


def copy(lines, kinds, s, e, k, prefix, stub):
    """One copy of region k: its own labels renamed, every jump out through stub(exit number, target)."""
    inner = {kinds[i][1] for i in range(s, e) if kinds[i][0] == "label"}
    out, exits = [], [0]

    def jump(m):
        if m[1] in inner:
            return f"goto {prefix}{k}_{m[1]};"
        exits[0] += 1
        return stub(exits[0], m[1])
    for i in range(s, e):
        if kinds[i][0] == "label":
            out.append(f"{prefix}{k}_{kinds[i][1]}:")
            continue
        t = kinds[i][1] if prefix == "N" else lines[i]
        # Redirect guest jumps before inserting the native-only abort edge.
        t = GOTO.sub(jump, t)
        out.append(t.replace("NXR_TICK()", f"{{ if (++xnx_->ticks >= xnx_->room || xnx_->bad) goto N{k}_ab; }}"))
    exits[0] += 1
    out.append("    " + stub(exits[0], f"R{k}_e"))
    return out


def rewrite_function(fn, body, mode):
    lines = body.split("\n")
    kinds = [classify(x) for x in lines]
    found = regions(lines, kinds)
    if not found or ENTER not in lines:
        return None, 0, 0
    out, at, statics = [], 0, []
    for k, (s, e) in enumerate(found):
        out += lines[at:s]
        first = kinds[s][1] if kinds[s][0] == "label" else None
        addr = next((ADDR.match(lines[i])[1] for i in range(s, e) if ADDR.match(lines[i])), fn)
        st, tick = f"snr{k}_", int(any("XB_TICK()" in lines[i] for i in range(s, e)))
        statics.append(f'    static XbpNxStat {st} = {{.addr = 0x{addr}u, .name = "region {k} of {fn}"}};')

        def nat(j, target, k=k, st=st):
            return (f"{{ if (!xbp_nx_end(xnx_, c)) goto N{k}_ab; {st}.native++; if (pnx_ != NXR_NATIVE) {{ "
                    f"if (pnx_ == NXR_CHECK) {{ XB_SAVE(&ckr_); xbp_nxr_check_native(&{st}, {j}u, c, xnx_, &ckr_); "
                    f"XB_LOAD(&svr_); pnx_ = NXR_CHECKING; goto T{k}_s; }} "
                    f"xbp_nx_time(&{st}, 0u, __rdtsc() - tnx_); }} goto {target}; }}")

        def trans(j, target, st=st):
            return (f"{{ if (pnx_ > NXR_NATIVE) {{ if (pnx_ == NXR_CHECKING) {{ XB_SAVE(&ckr_); "
                    f"xbp_nxr_check_tx(&{st}, {j}u, c, &ckr_); }} else xbp_nx_time(&{st}, "
                    f"pnx_ == NXR_TX_TIMED ? 1u : 0u, __rdtsc() - tnx_); }} goto {target}; }}")
        if first:
            out.append(f"{first}:")
        out += [f"    pnx_ = xbp_nxr_path(&{st}, &tnx_, {MODES[mode]});",
                f"    if (!(pnx_ & 1u)) goto T{k}_s;",
                "    XB_SAVE(&svr_);",
                "    if (pnx_ == NXR_CHECK) xbp_nxr_check_in(c, &svr_);",
                f"    if (!nx_begin(xnx_, c, {tick}u)) goto N{k}_ab;"]
        out += copy(lines, kinds, s, e, k, "N", nat)
        out += [f"N{k}_ab:",
                f"    XB_LOAD(&svr_); xbp_nx_abort(xnx_); {st}.why[xnx_->bad]++; if (pnx_ == NXR_CHECK) pnx_ = NXR_TX;",
                f"T{k}_s:"]
        out += copy(lines, kinds, s, e, k, "T", trans)
        out.append(f"R{k}_e: ;")
        at = e
    out += lines[at:]
    i = out.index(ENTER) + 1
    out[i:i] = ["    Nx xr_; Nx *const xnx_ = &xr_; NxRegs svr_, ckr_; u64 tnx_ = 0; u32 pnx_ = NXR_TX;"] + statics
    ops = sum(kinds[i][2] for s, e in found for i in range(s, e) if kinds[i][0] == "ins")
    return "\n".join(out), len(found), ops


def picked(game):
    """game.json native_x87_functions as addresses; empty means every function."""
    p = game / "game.json"
    names = json.loads(p.read_text(encoding="utf-8")).get("native_x87_functions", []) if p.exists() else []
    return frozenset(int(a, 16) for a in names)


def rewrite(text, mode, skip, only=frozenset()):
    """The unit with every function's regions written twice, or None; and (regions, x87 ops covered, x87 ops)."""
    parts, at, nreg, nops = [], 0, 0, 0
    total = len(X87_CALL.findall(text))
    for m in FUNC.finditer(text):
        if int(m[1], 16) in skip or (only and int(m[1], 16) not in only):
            continue
        new, r, ops = rewrite_function(m[1], m[2], mode)
        if new is None:
            continue
        parts += [text[at:m.start(2)], new]
        at, nreg, nops = m.end(2), nreg + r, nops + ops
    if not nreg:
        return None, (0, 0, total)
    head = '#pragma warning(disable: 4102 4702 4189)\n' + CLANG_UNUSED + '#include "xbp_nxr.h"\n'
    return head + "".join(parts) + text[at:], (nreg, nops, total)


def sources(tx_c, pre, game, out, mode):
    """tx_c: the final units; pre: unit name -> its text file before x87_block."""
    if mode == "off" or not game:
        return tx_c
    skip = {r["addr"] for r in nlib.rows(game / "lib" / "xdk_functions.tsv")}
    only = picked(game)
    out.mkdir(parents=True, exist_ok=True)
    result, units, regs, cov, tot = [], 0, 0, 0, 0
    big = 0
    for s in tx_c:
        src = pre.get(s.name, s).read_text(encoding="utf-8")
        if only and not any(int(m[1], 16) in only for m in FUNC.finditer(src)):
            result.append(s)
            continue
        if len(src) > MAX_UNIT:
            tot, big = tot + len(X87_CALL.findall(src)), big + 1
            result.append(s)
            continue
        text, (r, ops, total) = rewrite(src, mode, skip, only)
        tot += total
        if text is None:
            result.append(s)
            continue
        p = out / s.name
        if not p.exists() or p.read_text(encoding="utf-8") != text:
            p.write_text(text, encoding="utf-8")
        result.append(p)
        units, regs, cov = units + 1, regs + r, cov + ops
    for p in out.glob("*.c"):
        if p not in result:
            p.unlink()
    summary = {"mode": mode, "functions": sorted(f"{a:08x}" for a in only) or "all", "units": units, "too_large": big, "regions": regs, "x87_in_regions": cov, "x87_total": tot}
    (out / "native_x87.json").write_text(json.dumps(summary, indent=1), encoding="utf-8")
    print(f"native x87 regions: {regs} regions in {units} units, {cov} of {tot} x87 instructions; {big} units over {MAX_UNIT} bytes left plain")
    return result
