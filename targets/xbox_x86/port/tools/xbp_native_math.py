"""Native maths routines for the game's own functions (gen_xbox_x86.py --native-math off|on|check; game.json
"native_math"; XBP_NATIVE_MATH=off|on|check|native at run time). Runs before the native x87 regions.

Nearest existing: xbp_native_x87.py - answers each x87 instruction of a region in host double with per-instruction
guards and an undo log; xbp_native_lib.py - matches XDK library routines by the hash of their bytes. This pass
recognises a whole computation by its shape and answers it with one routine of the shared maths library
(targets/xbox_x86/port/runtime/ml_math.h), so the per-instruction costs go.

Recognition, by shape, never by address: a straight stretch of a translated function (no label, jump, call or trap
inside) whose x87 work is exactly sixteen binary32 stores, each a left-to-right sum of four products of two binary32
loads, where the loads come from two matrices of sixteen floats at a register or constant base and the products pair
row i of the first with row j (or column j) of the second: a 4x4 matrix product. The order in which each element adds
its four terms is recorded (it is part of the result). The integer instructions in the stretch are kept as they are.

The native copy reads both matrices at the stretch's top, calls ml_mat4_mul_pc53, then runs the integer instructions
with each x87 store replaced by its answer, in the original order, and writes the x87 registers, C1 and PE the
translation leaves. It answers only when exact (else the translation runs from the stretch's top, nothing written):
control word 0x027F-like (PC 53, round to nearest, all masked), the slots it pushes into empty, every input zero or
normal, every result inside binary32's normal range, and no store landing on a later load (checked from the base
registers at the top; a stretch whose own offsets overlap is not taken). Check mode runs both and compares every stored
float, the x87 slots it wrote, TOP, the empty bits and the status word, and counts differences."""
import argparse
import json
import pathlib

import xbp_math_profile
from xbp_native_x87 import CLANG_UNUSED
from xbp_native_math_find import FUNC, INS, REGS, ST, Reject, stretches

MODES = {"off": 0, "on": 1, "check": 2}


def parse(v):
    if v not in MODES:
        raise argparse.ArgumentTypeError("native-math is off, on or check")
    return v


def cbase(b):
    return "0u" if b == "K" else f"nme_{b}"


def caddr(a):
    return f"0x{a[1]:x}u" if a[0] == "K" else f"(nme_{a[0]} + 0x{a[1]:x}u)"


def cexpr(v, an):
    if v[0] == "ld":
        (ab, a0), (sb, s0) = an["a"], an["s"]
        for arr, (b, o) in (("a", (ab, a0)), ("s", (sb, s0))):
            d = (v[1][1] - o) & 0xffffffff
            if v[1][0] == b and d % 4 == 0 and d < 64:
                return f"mnm_.{arr}[{d // 4}]"
        raise Reject("a register keeps a load outside the matrices")
    op = " * " if v[0] == "mul" else " + "
    return "(" + cexpr(v[1], an) + op + cexpr(v[2], an) + ")"


def emit(lines, s, e, an, k, fn, mode):
    """The stretch's lines [s, e] written as the native copy and the translation, and the function's statics."""
    items, stores = an["items"], an["stores"]
    el = {n: 4 * ij[0] + ij[1] for n, ij, _ in an["elems"]}
    order = {4 * ij[0] + ij[1]: o for _, ij, o in an["elems"]}
    first = items[0][2] and INS.match(lines[items[0][0]])[1]
    c1 = "0u"
    if an["c1"][0] == "st":
        n = max(i for i, st in enumerate(stores) if st[3] is an["c1"][1])
        c1 = f"(ml_store_up(&mnm_, {el[n]}) ? XF_C1 : 0u)"
    slots = [(r, cexpr(v, an)) for r, v in sorted(an["slots"].items())]
    st = f"snm{k}_"
    table = ", ".join("{" + ", ".join(str(x) for x in order[n]) + "}" for n in range(16))
    statics = [f'    static XbpNmStat {st} = {{.s = {{.addr = 0x{first}u, .name = "mat4 product {k} of {fn}"}}}};',
               f"    static const unsigned char onm{k}_[16][4] = {{{table}}};"]
    (ab, a0), (sb, s0) = an["a"], an["s"]
    depth_mask = sum(1 << d for d in range(1, an["depth"] + 1))
    gaps = " || ".join(f"(u32)({cbase(x)} - {cbase(y)} - 0x{lo & 0xffffffff:x}u) <= 0x{hi - lo:x}u"
                       for x, y, lo, hi in an["gaps"]) or "0"
    out = [f"    /* {fn}: a 4x4 matrix product answered by the shared maths library (xbp_native_math.py) */",
           f"    pnm_ = xbp_nm_path(&{st}, &tnm_, {MODES[mode]}, c->fcw);",
           f"    if (!(pnm_ & 1u)) goto MT{k}_;",
           "    " + " ".join(f"nme_{r} = {r};" for r in REGS),
           f"    if ({gaps}) {{ {st}.s.why[NX_RANGE]++; goto MF{k}_; }}",
           f"    if (!xbp_nm_x87_ready(c, &{st}, 0x{depth_mask:x}u)) goto MF{k}_;",
           f"    for (u32 q_ = 0; q_ < 16u; q_++) {{ nmab_[q_] = rd32({caddr((ab, a0))} + 4u * q_); "
           f"nmsb_[q_] = rd32({caddr((sb, s0))} + 4u * q_); }}",
           f"    ml_mat4_mul_pc53(&mnm_, nmab_, nmsb_, {an['form']}, onm{k}_, !(c->fsw & XF_PE));",
           f"    if (mnm_.refused) {{ {st}.s.why[NX_OPERAND]++; goto MF{k}_; }}",
           "    nmfsw_ = c->fsw, nmtop_ = c->ftop, nmemp_ = c->fempty;",
           f"    if (pnm_ == NXR_CHECK) {{ pnm_ = NXR_CHECKING; goto MT{k}_; }}"]
    for n_, (i, kd, code) in enumerate(items):
        if kd == "int":
            out.append(lines[i])
            continue
        m = ST.match(code)
        if m:
            n = next(x for x, sto in enumerate(stores) if sto[0] == n_)
            out.append(f"    wr32({m[2]}, xbp_nm_bits(mnm_.f[{el[n]}]));")
    out += [f"    c->st[(c->ftop + {r & 7}u) & 7u] = xbp_nm_80({x});" for r, x in slots]
    out += [f"    c->fsw = (c->fsw & ~XF_C1) | (mnm_.inexact ? XF_PE : 0u) | {c1};",
            f"    xbp_nm_done(&{st}, pnm_, tnm_);", f"    goto ME{k}_;", f"MF{k}_:", "    pnm_ = NXR_TX;", f"MT{k}_:"]
    out += lines[s:e + 1]
    last = {}
    for n, sto in enumerate(stores):
        last[sto[1]] = n
    cmp = [f"xbp_nm_cmp(&{st}, 0x{a[1]:x}u, rd32({caddr(a)}), xbp_nm_bits(mnm_.f[{el[n]}]));"
           for a, n in sorted(last.items(), key=lambda x: x[1]) if stores[n][3] is not None]
    cmp += [f"xbp_nm_cmp80(&{st}, {r}, c->st[(c->ftop + {r & 7}u) & 7u], xbp_nm_80({x}));" for r, x in slots]
    cmp += [f"xbp_nm_cmp(&{st}, 0xf5u, c->fsw, (nmfsw_ & ~XF_C1) | (mnm_.inexact ? XF_PE : 0u) | {c1});",
            f"xbp_nm_cmp(&{st}, 0xf7u, c->ftop | c->fempty << 8, nmtop_ | nmemp_ << 8);", f"xbp_nm_checked(&{st});"]
    out += [f"    if (pnm_ == NXR_CHECKING) {{", *("        " + x for x in cmp),
            f"    }} else if (pnm_ == NXR_TX_TIMED) xbp_nx_time(&{st}.s, 1u, __rdtsc() - tnm_);", f"ME{k}_: ;"]
    return out, statics


def rewrite(text, mode, skip=frozenset(), only=None):
    """The unit with every recognised stretch written twice, or None; and the functions taken. only: the functions a
    profile lists, None for any."""
    parts, at, taken = [], 0, []
    for m in FUNC.finditer(text):
        if int(m[1], 16) in skip or only is not None and int(m[1], 16) not in only:
            continue
        lines, found = stretches(m[2])
        if not found or "    XB_ENTER(c);" not in lines:
            continue
        out, statics, prev = [], [], 0
        for k, (s, e, an) in enumerate(found):
            try:
                code, st = emit(lines, s, e, an, k, m[1], mode)
            except Reject:
                continue
            out += lines[prev:s] + code
            statics += st
            prev = e + 1
        if not statics:
            continue
        out += lines[prev:]
        i = out.index("    XB_ENTER(c);") + 1
        out[i:i] = ["    MlMat4 mnm_; u32 pnm_, nmab_[16], nmsb_[16], nmfsw_ = 0, nmtop_ = 0, nmemp_ = 0; u64 tnm_ = 0;",
                    "    u32 " + ", ".join(f"nme_{r} = 0" for r in REGS) + ";"] + statics
        parts += [text[at:m.start(2)], "\n".join(out)]
        at = m.end(2)
        taken.append(int(m[1], 16))
    if not taken:
        return None, []
    head = '#pragma warning(disable: 4102 4189)\n' + CLANG_UNUSED + '#include "xbp_nm.h"\n'
    return head + "".join(parts) + text[at:], taken


def sources(tx_c, pre, game, out, mode, lib_rows=(), only=None):
    """tx_c: the final units; pre: unit name -> its text before x87_block. Returns (units, functions taken)."""
    if mode == "off" or not game or only is not None and not only:
        return tx_c, set()
    out.mkdir(parents=True, exist_ok=True)
    skip = frozenset(lib_rows)
    result, taken = [], set()
    for s in tx_c:
        src = pre.get(s.name, s).read_text(encoding="utf-8")
        if src.count("xb_fst32") < 16:
            result.append(s)
            continue
        text, fns = rewrite(src, mode, skip, only)
        if text is None:
            result.append(s)
            continue
        p = out / s.name
        if not p.exists() or p.read_text(encoding="utf-8") != text:
            p.write_text(text, encoding="utf-8")
        result.append(p)
        taken.update(fns)
    if only and (missing := sorted(only - taken)):
        xbp_math_profile.fail(f"{missing[0]:08x}: the recogniser finds no 4x4 matrix product there")
    for p in out.glob("*.c"):
        if p not in result:
            p.unlink()
    (out / "native_math.json").write_text(json.dumps({"mode": mode, "functions": sorted(f"{a:08x}" for a in taken)},
                                                     indent=1), encoding="utf-8")
    print(f"native maths: {len(taken)} functions answered by the shared library (4x4 matrix product)")
    return result, taken


def with_regions(tx_c, pre, game, variant, mode, native_x87, only=None):
    """Native maths, then the native x87 regions (xbp_native_x87.py) on the units it left. Off (the default): exactly the
    regions pass alone. Returns (units, the native maths units)."""
    import xbp_native_lib
    import xbp_native_x87
    lib_rows = [r["addr"] for r in xbp_native_lib.rows(game / "lib" / "xdk_functions.tsv")] if game else []
    tx_c, _ = sources(tx_c, pre, game, variant / "nm", mode, lib_rows, only)
    nm = {s for s in tx_c if s.parent == variant / "nm"}
    if not nm:
        return xbp_native_x87.sources(tx_c, pre, game, variant / "nx87", native_x87), nm
    rest = xbp_native_x87.sources([s for s in tx_c if s not in nm], pre, game, variant / "nx87", native_x87)
    return sorted(rest + sorted(nm), key=lambda s: s.name), nm


def stage(kit, tx_c, pre_x87, kit_c, addon_deps, RUNTIME):
    """gen_xbox_x86.py's native passes on the final units (moved here whole): native maths (the functions the game's
    profile lists, then the recognised stretches), the native x87 regions, matched library routines, their runtime files
    and the stamp that drops flipped objects. Returns the units."""
    import xbp_native_lib
    plain_units = set(tx_c)
    # Native maths first (per game, game.json "native_math", default off): it keeps its functions out of the others.
    listed = kit.native_math_functions
    reserved = kit.native_c.functions.keys() | kit.native_c.hook_sites
    if kit.native_math != "off" and (bad := sorted(reserved.intersection(listed or {}))):
        xbp_math_profile.fail(f"native_c or hook collision at 0x{bad[0]:08x}")
    automatic = kit.native_math != "off" and listed is None
    whole_list = xbp_math_profile.discover(kit.wsdir, kit.game, tx_c, reserved) if automatic else listed
    whole, tx_c = xbp_math_profile.sources(tx_c, kit.wsdir, whole_list, kit.variant / "nmf", kit.native_math, reserved)
    tx_c, nm_units = with_regions(tx_c, pre_x87, kit.game, kit.variant, kit.native_math, kit.native_x87,
                                  xbp_math_profile.stretches(listed))
    tx_c = xbp_native_lib.sources(tx_c, kit.wsdir, kit.game, kit.variant / "nlib", kit.native_lib, reserved=reserved)
    if whole:
        nm_units, tx_c = nm_units | set(whole), sorted(tx_c + whole, key=lambda s: s.name)
    kit.native_c.reserve_sdk(int(p.stem, 16) for p in tx_c if p in nm_units or p.parent == kit.variant / "nlib")
    if (kit.native_lib != "off" or kit.native_x87 != "off" or nm_units) and kit.game:
        nx_h = max((RUNTIME / n).stat().st_mtime for n in ("xbp_nx.h", "xbp_nx_ops.h", "xbp_nxr.h", "xbp_nx.c"))
        added = [RUNTIME / "xbp_nx.c"]
        if nm_units:
            nm_h = [RUNTIME / n for n in ("ml_math.h", "xbp_nm.h", "xbp_nm.c")]
            if whole:
                nm_h += [RUNTIME / "xbp_math.h", RUNTIME / "xbp_math_extra.h"]
            nx_h = max([nx_h] + [p.stat().st_mtime for p in nm_h])
            added += [RUNTIME / "xbp_nm.c"] + [RUNTIME / "xbp_math.c"] * bool(whole)
        if any(e["routine"].startswith("xbox.xg.") for e in (whole_list or {}).values()) and whole:
            added.append(RUNTIME / "xbp_xg.c")
            nx_h = max(nx_h, *(p.stat().st_mtime for p in RUNTIME.glob("xbp_xg*.h")))
        kit_c += added
        addon_deps.update({s: nx_h for s in tx_c if s not in plain_units} | {k: nx_h for k in added})
    # A function's object is shared by its plain and native unit: recompile every unit whose side changed since the
    # last build (either way). With both off before and now there is no stamp and nothing changes.
    stamp = kit.variant / "native_lib.stamp"
    prev = json.loads(stamp.read_text(encoding="utf-8")) if stamp.exists() else {"mode": "off", "units": []}
    cur = {"mode": [kit.native_lib, kit.native_x87] + ([kit.native_math] if nm_units else []),
           "units": sorted(s.stem for s in tx_c if s not in plain_units)}
    if nm_units:  # a function can also move between the native folders
        cur["math"] = sorted(f"{s.parent.name}/{s.stem}" for s in nm_units)
    left = {p for d in ("nlib", "nx87", "nm", "nmf") for p in (kit.variant / d).glob("*.c") if p.stem not in cur["units"]}
    for p in left:  # no longer native: its object must come from the plain unit again
        p.unlink()
    left = {p.stem for p in left}
    if prev != cur or left:  # drop the flipped objects now, so a build that stops early cannot keep the other side's
        for unit in set(prev["units"]) | set(cur["units"]) | left:
            (kit.obj / (unit + ".obj")).unlink(missing_ok=True)
        stamp.write_text(json.dumps(cur), encoding="utf-8")
    return tx_c


def survey(units):
    """Count recognised functions in a folder of translated units (no build)."""
    hits = []
    for p in sorted(pathlib.Path(units).glob("*.c")):
        t = p.read_text(encoding="utf-8", errors="replace")
        if t.count("xb_fst32") < 16:
            continue
        for m in FUNC.finditer(t):
            lines, found = stretches(m[2])
            for s, e, an in found:
                hits.append(f"{m[1]} form {'row-row' if an['form'] == 0 else 'row-col'} order "
                            + ",".join("".join(map(str, o)) for _, _, o in sorted(an["elems"], key=lambda x: x[1])))
    print(json.dumps({"units": str(units), "stretches": len(hits), "functions": len({h[:8] for h in hits}),
                      "hits": hits}, indent=1))


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["survey", "show"])
    ap.add_argument("units")
    ap.add_argument("--fn")
    a = ap.parse_args()
    if a.cmd == "survey":
        survey(a.units)
    else:
        text, fns = rewrite((pathlib.Path(a.units) / f"{a.fn}.c").read_text(encoding="utf-8"), "on")
        print(text if text else "no stretch")
