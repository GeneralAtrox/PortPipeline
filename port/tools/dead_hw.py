"""The stubs that belong to hardware no port has (modem, PPP, keyboard, light gun, microphone, serial port, crash dump):
gen_port.py writes each as port_dead_hw(address, family), which logs once and answers "no device", instead of a stub that
ends the run (runtime/port_stub.c). stub_gate.py counts them apart. Only a function that would be a stub is ever asked
about, so translated C, readable C and the kit's own modules are never replaced.

What says a stub is one, from dead_hw_signatures.json (no game's addresses):
  name       the registry's name matches a pattern, or is one a listed kit module defines; also the Function ID name of a
             function the registry leaves unnamed, when game.json sdk_auto gives the table
  string     it holds a string only that library has (the catalog's strings)
  register   it loads an address of the device's registers
  closure    unnamed, and every function that refers to it is one already; none held in a data table of pointers counts
and from game.json "dead_hw": {"modem": ["first-end", ...]}, address ranges a person has read in that game (the
end is not included). A range or the closure takes unnamed functions only: a linker puts named engine code between a
library's objects (Power Stone 2's Vec3_LengthSq sits inside the modem's range).

A name in must_work or allow_stubs stays a stub: the game's own word on it wins.

Nearest existing: sdk/net_none.c - the network library's names with their real prototypes, for a game whose registry has
the same ones; tools/sdk_classify.py - names library functions for a person, chooses nothing at build time.
"""
import bisect
import collections
import functools
import json
import pathlib
import re

import sdk_auto

FILE = pathlib.Path(__file__).resolve().parent / "dead_hw_signatures.json"
FIELDS = {"what", "names", "modules", "strings", "registers", "returns"}
RANGE = re.compile(r"([0-9a-f]{8})-([0-9a-f]{8})", re.I)


@functools.cache
def signatures(path=FILE):
    """{family: {"names": [regex], "modules": {name}, "strings": [text], "registers": [(first, last)], "returns": {C type: value}}}."""
    out = {}
    for fam, s in json.loads(pathlib.Path(path).read_text(encoding="utf-8"))["families"].items():
        if not re.fullmatch(r"[a-z][a-z-]*", fam) or set(s) - FIELDS or not set(s) - {"what", "returns"}:
            raise SystemExit(f"{path}: family {fam!r}: lower-case letters and '-', with one of {', '.join(sorted(FIELDS - {'what', 'returns'}))}")
        out[fam] = {"names": [re.compile(x) for x in s.get("names", [])], "strings": s.get("strings", []),
                    "modules": {n for m in s.get("modules", []) for n, _ in sdk_auto.module_protos(m)},
                    "registers": [(int(a, 16), int(b, 16)) for a, b in s.get("registers", [])],
                    "returns": {t: int(v) for t, v in s.get("returns", {}).items()}}
    return out


def config(value, error):
    """game.json dead_hw, checked: {family: [(first, end)]}."""
    out, known = {}, signatures() if value else {}
    if value is not None and not isinstance(value, dict):
        raise error('game.json dead_hw: {"modem": ["first-end", ...]} (family: address ranges, end not included)')
    for fam, rows in (value or {}).items():
        got = [RANGE.fullmatch(x) if isinstance(x, str) else None for x in rows] if isinstance(rows, list) else [None]
        if fam not in known or not all(m and int(m[1], 16) < int(m[2], 16) for m in got):
            raise error(f"game.json dead_hw {fam!r}: {rows!r} (a family of dead_hw_signatures.json: {', '.join(known)}; "
                        "a list of \"first-end\" 8-digit hex addresses)")
        out[fam] = [(int(m[1], 16), int(m[2], 16)) for m in got]
    return out


def references(image, base, bodies, starts):
    """({function: functions that refer to it}, {function: other words it loads}, functions a data word holds). bodies:
    [(lo, hi, entry)] as ints. A branch, a bsr or a literal-pool word is a reference; a literal pool read as code can
    only add one, which makes the closure keep more stubs."""
    end, refs, loads, pools = base + len(image), collections.defaultdict(set), collections.defaultdict(set), set()
    halves = memoryview(image[:len(image) & ~3]).cast("H")
    words = memoryview(image[:len(image) & ~3]).cast("I")

    def fold(w):
        return (w & 0x1FFFFFFF) | 0x80000000 if w >> 29 in (0, 4, 5) else 0

    for lo, hi, e in bodies:
        for pc in range(max(lo, base), min(hi, end - 1), 2):
            if (pc - base) // 2 >= len(halves):
                break
            w = halves[(pc - base) // 2]
            top = w >> 12
            if top == 0xD:  # mov.l @(disp,PC),Rn
                at = (pc & ~3) + 4 + (w & 0xFF) * 4
                if base <= at < base + 4 * len(words):
                    v = words[(at - base) // 4]
                    pools.add(at)
                    if fold(v) in starts:
                        refs[fold(v)].add(e)
                    else:
                        loads[e].add(v)
            elif top in (0xA, 0xB):  # bra, bsr
                refs[(pc + 4 + ((w & 0xFFF) - ((w & 0x800) << 1)) * 2) & 0xFFFFFFFF].add(e)
            elif w >> 8 in (0x89, 0x8B, 0x8D, 0x8F):  # bt, bf, bt/s, bf/s
                refs[(pc + 4 + ((w & 0xFF) - ((w & 0x80) << 1)) * 2) & 0xFFFFFFFF].add(e)
    lows = [b[0] for b in bodies]

    def in_body(a):
        k = bisect.bisect_right(lows, a) - 1
        return k >= 0 and a < bodies[k][1]

    held = {fold(v) for i, v in enumerate(words) if fold(v) in starts and base + 4 * i not in pools and not in_body(base + 4 * i)}
    return {t: s - {t} for t, s in refs.items() if t in starts}, loads, held


@functools.cache
def keep_fatal(path=FILE):
    """[regex] of names that must always stay fatal stubs (real halts and crash dumpers)."""
    return [re.compile(x) for x in json.loads(pathlib.Path(path).read_text(encoding="utf-8")).get("keep_fatal", [])]


def match(sigs, stubs, names, strings, ranges, refs, loads, held, fatal=None):
    """{addr: family} of the stubs (ints) that are dead hardware. names: the registry's, strings: the catalog's."""
    out = {}
    fatal = keep_fatal() if fatal is None else fatal

    def named(a):
        return not names.get(a, "fn_").startswith("fn_")

    def is_fatal(a):
        n = names.get(a, "")
        return bool(n) and any(r.fullmatch(n) for r in fatal)

    for a in sorted(stubs):
        if is_fatal(a):
            continue
        for fam, s in sigs.items():
            if (any(r.fullmatch(names.get(a, "")) for r in s["names"]) or names.get(a) in s["modules"] or any(x in t for x in s["strings"] for t in strings.get(a, ()))
                    or any(lo <= v <= hi for lo, hi in s["registers"] for v in loads.get(a, ()))
                    or not named(a) and any(lo <= a < hi for lo, hi in ranges.get(fam, ()))):
                out[a] = fam
                break
    todo = True
    while todo:
        todo = {a: out[min(refs[a])] for a in stubs if a not in out and not named(a) and not is_fatal(a) and a not in held
                and refs.get(a) and all(x in out for x in refs[a])}
        out.update(todo)
    return out


def find(cfg, paths, names, rows, stubs):
    """{8-digit address: family} for gen_port.py. names: {address: C name}, rows: the catalog's, stubs: the addresses it
    is about to write a stub for."""
    names = {**sdk_auto.fid_names(cfg), **{x: n for x, n in names.items() if not n.startswith("fn_")}}
    must = pathlib.Path(cfg["must_work"]).read_text(encoding="utf-8").split() if cfg.get("must_work") else []
    keep = {*must, *(cfg.get("allow_stubs") or ())}
    ask = {int(x, 16) for x in stubs if x not in keep and names.get(x) not in keep}
    conf = paths.config()
    base = int(str(conf["load_address"]), 16)
    bodies = sorted((int(p[1], 16), int(p[2], 16), int(p[0], 16)) for p in
                    (ln.split() for ln in paths.FUNCTION_BODIES.read_text(encoding="utf-8").splitlines()) if len(p) == 3)
    starts = {int(f["addr"], 16) for f in rows}
    got = match(signatures(), ask, {int(x, 16): n for x, n in names.items()},
                {int(f["addr"], 16): f.get("strings") or () for f in rows}, cfg.get("dead_hw") or {},
                *references(pathlib.Path(conf["binary_path"]).read_bytes(), base, bodies, starts))
    return {f"{a:08x}": fam for a, fam in sorted(got.items())}


def result(fam, ctype):
    """The family's "no device" value for a function that returns ctype."""
    return signatures()[fam]["returns"].get(ctype.strip(), 0)


def summary(fams):
    """"N dead-hw routines routed to port_dead_hw (modem 3, ...)" for the report and the gate."""
    n = collections.Counter(fams)
    return f"{sum(n.values())} dead-hw routines routed to port_dead_hw" + (
        f" ({', '.join(f'{k} {v}' for k, v in sorted(n.items()))})" if n else "")
