"""One small made-up program per instruction the translator accepts, so every one of them can be judged on its own.

    py -3.12 targets/ps2_ee/tools/corpus.py --work FOLDER [--vectors 96]

Operands are loaded from memory, where the vectors put zeros, small counts, ordinary floats and arbitrary words; every
register, flag and stored byte is compared as for a real function. Prints the verdicts and the names refused."""
import argparse
import json
from pathlib import Path
import random
import struct
import sys

REPO = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO))

from targets.ps2_ee import ee_check, ee_compare, ee_image  # noqa: E402
from targets.ps2_ee.eetranslate.cfg import discover  # noqa: E402
from targets.ps2_ee.eetranslate.decode import decode  # noqa: E402
from targets.ps2_ee.eetranslate.emit import emit  # noqa: E402

BASE, ROUNDS = 0x00200000, 6
EDGES = (0, 0x80000000, 0x007fffff, 0x00800000, 0x80800000, 0x3f800000, 0xbf800000, 0x7f7fffff, 0x7fffffff, 0xffffffff,
         0x7f800000, 0x3f7fffff, 0x4b000000, 0x4effffff, 0x4f000000, 1, 0x7fff8000, 0x80007fff, 0x807f7f80, 0x00ff00ff)
RETURN = [0x03e00008, 0]
SIZES = {30: 16, 31: 16, 54: 16, 62: 16, 33: 2, 37: 2, 41: 2, 35: 4, 39: 4, 43: 4, 49: 4, 57: 4, 55: 8, 63: 8}


def encodings():
    """One word per name, register fields empty; the names no part of the translator takes."""
    words = [op << 26 for op in range(2, 64) if op not in (16, 17, 18, 28)]
    words += [fn for fn in range(64)] + [1 << 26 | t << 16 for t in range(32)]
    words += [16 << 26 | s << 21 | t << 16 for s in (0, 4, 8) for t in range(4)] + [0x40006000]
    words += [16 << 26 | 1 << 25 | fn for fn in range(64)]
    words += [17 << 26 | s << 21 | 31 << 11 for s in (0, 2, 4, 6)] + [17 << 26 | 8 << 21 | t << 16 for t in range(4)]
    words += [17 << 26 | 16 << 21 | fn for fn in range(64)] + [0x46800020]
    words += [18 << 26 | s << 21 for s in (1, 2, 5, 6)] + [18 << 26 | 8 << 21 | t << 16 for t in range(4)]
    words += [18 << 26 | 1 << 25 | fn for fn in range(60)]
    words += [18 << 26 | 1 << 25 | h << 6 | 60 | k for h in range(32) for k in range(4)]
    words += [28 << 26 | h << 6 | fn for fn in range(64) for h in range(32)]
    found = {}
    for w in words:
        try:
            found.setdefault(decode(w, BASE).name, w)
        except ValueError:
            pass
    return found


def loads(rnd, op, w):
    """Words that fill the registers an instruction reads: 8 to 11 general, 4 to 7 float, 1 to 6 vector."""
    out = [30 << 26 | 4 << 21 | 8 + k << 16 | 16*rnd.randrange(16) for k in range(4)]
    if op in (17, 49, 57):
        out += [49 << 26 | 4 << 21 | 4 + k << 16 | 4*rnd.randrange(64) for k in range(4)]
    if op in (18, 54, 62):
        out += [54 << 26 | 4 << 21 | 1 + k << 16 | 16*rnd.randrange(16) for k in range(6)]
    return out


def edges(rnd, op):
    """Now and then an operand made of a boundary value, in all its lanes."""
    out = []
    for target in (8, 9):
        if rnd.random() < .5:
            v = rnd.choice(EDGES)
            out += [15 << 26 | target << 16 | v >> 16, 13 << 26 | target << 21 | target << 16 | v & 0xffff]
            if rnd.random() < .7:
                out += [0x70000488 | target << 21 | target << 16 | target << 11,       # pextlw: both low words
                        0x70000389 | target << 21 | target << 16 | target << 11]       # pcpyld: both halves
            if op == 17:
                out.append(0x44800000 | target << 16 | target - 4 << 11)               # mtc1 f4 or f5
            if op == 18:
                out.append(0x48a00000 | target << 16 | target - 7 << 11)               # qmtc2 vf1 or vf2
    return out


def dump(op, place):
    """Store what a round left, before the next one writes over it."""
    at = lambda k: 4 << 21 | 0x400 + place*0x200 + k                                   # noqa: E731
    out = [31 << 26 | r << 16 | at(16*k) for k, r in enumerate((2, 3, 8, 9, 10, 11, 12, 13, 14, 15, 24, 25))]
    if op in (17, 49, 57):
        out += [57 << 26 | f << 16 | at(0xc0 + 4*(f-4)) for f in range(4, 12)]
        out += [0x44400000 | 15 << 16 | 31 << 11, 43 << 26 | 15 << 16 | at(0xe0)]      # cfc1
    if op in (18, 54, 62):
        out += [62 << 26 | v << 16 | at(0xc0 + 16*v) for v in range(1, 7)]
        for k, control in enumerate((1, 2, 3, 4, 5, 6, 16, 17, 18, 20, 21, 22)):
            out += [0x48400000 | 15 << 16 | control << 11, 43 << 26 | 15 << 16 | at(0x130 + 4*k)]     # cfc2
    if op in (0, 28):
        out += [0x70000209 | 12 << 11, 31 << 26 | 12 << 16 | at(0xc0), 0x70000249 | 12 << 11,
                31 << 26 | 12 << 16 | at(0xd0), 0x28 | 12 << 11, 43 << 26 | 12 << 16 | at(0xe0)]     # HI, LO, SA
    return out


def filled(rnd, w, turn=0):
    """The word with registers, shift counts, masks and immediates in it. turn: the round, to go through choices."""
    op, sub, fn = w >> 26, w >> 21 & 31, w & 63
    pick, dest = (lambda: rnd.randrange(8, 12)), rnd.choice((2, 3, 12, 13, 14, 15, 24, 25, 9))
    if op == 0:
        shift = fn < 4 or fn >= 56
        has_s, has_t = not shift and fn not in (16, 18, 40, 15), fn not in (16, 17, 18, 19, 40, 41, 15)
        has_d = fn not in (15, 17, 19, 26, 27, 41) and fn < 48 or shift
        return (w | (pick() << 21 if has_s else 0) | (pick() << 16 if has_t else 0) | (dest << 11 if has_d else 0)
                | (rnd.randrange(32) << 6 if shift else 0))
    if op == 1:
        return w | pick() << 21 | rnd.randrange(16)
    if op == 28:
        shift = rnd.randrange(32) << 6 if fn >= 52 else 0
        out_only, in_only = fn in (16, 18), fn in (17, 19)
        return (w | (0 if out_only else pick() << 21) | (0 if out_only or in_only else pick() << 16)
                | (0 if in_only or fn in (26, 27) else dest << 11) | shift)
    if op == 16:
        return w | (dest << 16 if sub == 0 else 0)
    if op == 17:
        if sub >= 16:
            f = (lambda: rnd.randrange(4, 8))
            return w | (f() << 16 if sub == 16 else 0) | f() << 11 | rnd.randrange(4, 12) << 6
        return w | (dest if sub < 4 else pick()) << 16 | (0 if w >> 11 & 31 else rnd.randrange(4, 8) << 11)
    if op == 18:
        return vector(rnd, w, sub, fn, dest, pick(), turn)
    if op in SIZES or op in (26, 27, 32, 34, 36, 38, 40, 42, 44, 45, 46, 47, 51):
        target = rnd.randrange(4, 8) if op in (49, 57) else rnd.randrange(1, 7) if op in (54, 62) else pick()
        return w | 4 << 21 | target << 16 | 0x100 + SIZES.get(op, 1)*rnd.randrange(256 // SIZES.get(op, 1))
    return w | (pick() << 21 if op != 15 else 0) | dest << 16 | rnd.randrange(0x10000)


def vector(rnd, w, sub, fn, dest, source, turn):
    v = (lambda: rnd.randrange(1, 7))
    if sub < 16:
        d = v() if sub in (1, 5) else (16, 18, 20, 21, 22, 5)[turn % 6]
        return w | (dest if sub < 4 else source) << 16 | d << 11
    code = fn & 3 | (w >> 6 & 31) << 2 if fn >= 60 else -1
    if code == 59:                                     # vwaitq
        return w
    if code in (56, 57, 58):                           # vdiv, vsqrt, vrsqrt: one lane each
        return w | rnd.randrange(16) << 21 | v() << 16 | v() << 11
    if code in (47,):                                  # vnop
        return w
    integer = 48 <= fn < 56
    d = 0 if fn >= 60 else rnd.randrange(16) << 6 if integer else rnd.randrange(12) << 6
    mask = 0 if integer else 14 if fn == 46 or code in (31, 46) else rnd.randrange(1, 16)
    return w | mask << 21 | v() << 16 | v() << 11 | d


def program(name, w):
    """The function's words: six rounds of loads and the instruction, or one branch over an instruction."""
    rnd, out, op = random.Random(name), [], w >> 26
    links = op == 1 and w >> 20 & 1
    if links:
        out += [0x03e0882d, 0x0080802d]                # daddu s1,ra,zero; daddu s0,a0,zero: a call changes both
    for turn in range(1 if name.startswith("t") else ROUNDS):   # a taken trap ends the vector
        out += loads(rnd, op, w) + edges(rnd, op)
        ins = decode(w, BASE)
        if ins.control:
            compare = 0x46000032 | 5 << 16 | 4 << 11   # c.eq.s f4,f5
            if op == 17:
                out += [49 << 26 | 4 << 21 | 4 << 16, 49 << 26 | 4 << 21 | 5 << 16 | 4*rnd.randrange(4), compare, 0]
            fields = 8 << 21 | (rnd.choice((8, 9)) << 16 if op in (4, 5, 20, 21) else 0) if op != 17 else 0
            out += [w | fields | 3, 0x24420001, 0x24630001, 0x25ad0001]
            if links:
                out.append(0x0200202d)                 # daddu a0,s0,zero
        else:
            out.append(filled(rnd, w, turn))
            if name in ("vdiv", "vsqrt", "vrsqrt"):
                out.append(0x4a0003bf)                 # vwaitq
        out += dump(op, turn)
    return out + ([0x0220f82d] if links else []) + RETURN


def places():
    """Programs for the kinds of address: store before any load, scratchpad, uncached RAM, hardware registers."""
    def moves(base, offsets):
        out = [15 << 26 | 8 << 16 | base]
        for k, at in enumerate(offsets):
            out += [op << 26 | 8 << 21 | reg << 16 | at for op, reg in ((55, 2), (30, 9), (31, 5), (63, 6), (35, 3), (40, 7))]
            out += [31 << 26 | 4 << 21 | r << 16 | 64*k + 16*i for i, r in enumerate((2, 9, 3))]
        return out + RETURN
    window = [0x3c082000, 0x01044025, 0xad050000, 0x8c820000, 0x8d030010, 0xac830020, *RETURN]       # a0 | 0x20000000
    return {"its neighbours": neighbours, "store first": [40 << 26 | 4 << 21 | 5 << 16, 43 << 26 | 4 << 21 | 6 << 16 | 16, *RETURN],
            "scratchpad": moves(0x7000, (0, 0x40, 0x3ff0)), "uncached": window,
            "zero divisors": by_zero(), "hardware registers": moves(0x1000, (0, 0x800)),
            "last hardware register": moves(0x13ff, (0x7ff0,))}


def neighbours(start):
    """Reads the words just before and just after itself: only its own words are forbidden."""
    body = [15 << 26 | 8 << 16 | start >> 16, 13 << 26 | 8 << 21 | 8 << 16 | start & 0xffff, 0x8d02fffc, 0x8d030000 | 4*8,
            0xac820000, 0xac830004, *RETURN]
    assert len(body) == 8
    return body


def by_zero():
    """div.s and rsqrt.s with every pair of signs over a zero divisor; the quotient and the flags are stored."""
    out = []
    for k in range(8):
        for f, high in ((4, 0x3fc0 | (k & 1) << 15), (5, (k & 2) << 14)):
            out += [15 << 26 | 8 << 16 | high, 0x44800000 | 8 << 16 | f << 11]
        out += [0x46000000 | 5 << 16 | 4 << 11 | 6 << 6 | (22 if k & 4 else 3), 0x44400000 | 9 << 16 | 31 << 11,
                57 << 26 | 4 << 21 | 6 << 16 | 8*k, 43 << 26 | 4 << 21 | 9 << 16 | 8*k + 4]
    return out + RETURN


def build():
    """(image, [(name, start, end)], refused names)."""
    words, rows, refused = [], [], []
    bodies = {n: program(n, w) for n, w in encodings().items() if n not in ("j", "jal", "jr", "jalr", "break")}
    for name, body in {**bodies, **places()}.items():  # every real function has those; break has no valid vector
        start = BASE + 4*len(words)
        body = body(start) if callable(body) else body
        image = ee_image.Image([ee_image.Segment(start, struct.pack(f"<{len(body)}I", *body), 4*len(body))])
        try:
            nodes, tables = discover(image, start, start + 4*len(body))
            emit(nodes, tables, "fn_00000000")
        except ValueError as error:
            refused.append((name, str(error)))
            continue
        rows.append((name, start, start + 4*len(body)))
        words += body
    data = struct.pack(f"<{len(words)}I", *words)
    return ee_image.Image([ee_image.Segment(BASE, data, len(data))]), rows, refused


def prepare(count):
    """(sources, vectors, names) of the instructions that got vectors, the names that did not, the refused."""
    image, rows, refused = build()
    sources, batches, names, none = [], [], [], []
    for name, start, end in rows:
        vectors, _, why = ee_compare.suite(image, start, end, start, count)
        if not vectors:
            none.append((name, why))
            continue
        nodes, tables = discover(image, start, end)
        sources.append(emit(nodes, tables, f"fn_{start:08x}"))
        batches.append(vectors)
        names.append(name)
    return sources, batches, names, none, refused


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--work", type=Path, required=True)
    p.add_argument("--vectors", type=int, default=96)
    args = p.parse_args()
    cfg = json.loads((REPO/"config.local.json").read_text())
    sources, batches, names, none, refused = prepare(args.vectors)
    results = ee_check.run(ee_check.build(cfg, args.work, sources), batches)
    bad = [(n, next(e for e in errors if e)) for n, errors in zip(names, results) if any(errors)]
    print(f"{len(names)} instructions judged on {sum(map(len, batches))} vectors: {len(names) - len(bad)} PASS, {len(bad)} FAIL")
    for name, why in bad:
        print(f"  FAIL {name}: {why[:150]}")
    print("fewest vectors:", sorted((len(b), n) for b, n in zip(batches, names))[:5])
    print("no vectors:", none)
    print("refused:", " ".join(sorted(n for n, _ in refused)))
    return bool(bad)


if __name__ == "__main__":
    raise SystemExit(main())
