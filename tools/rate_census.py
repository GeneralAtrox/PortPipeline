"""The rate census: which of a game's values keep time per second and which per tick, from two runs of one route.

Reads the kit's census files (--rate-census, port/base/rate_census.c: a baseline tick, then only the 4-byte words that
changed at each sample time on the console's clock). The pair is one run at the original tick rate (A, e.g. 30) and
one at 60 (B) that forked from it at the baseline tick, so both start from the same memory (the hash in each file must
match). Optionally a second run at A's rate (--same) shows which words are noise: anything that differs between two
identical runs is not judged.

Classes, per word, from its values at the same clock times in both runs (the baseline value is shared):
  per_second   the same value at the same game time at both rates (also values that only change at scripted events)
  per_tick     its change since the baseline grows twice as fast per second at 60 (counters, countdowns, x += c)
  smoothing    differs, but not by 2x: approaches the same place faster or slower at 60 (v *= d, v += (t - v) * a)
  not_comparable  pointers, noise (differs between two identical runs), events (fewer than 3 changes in the window:
               one-off changes that came at a different time), or values whose paths diverge
  buffer       words in pages a quarter or more rewritten in a quarter or more of the samples (vertex, push and
               sound buffers, decompressed data): set apart, not judged
A word is judged over the 4 s after it first differs (8 samples at 0.5 s), before later consequences pile up.
Each word also gets the sample where it first differs; the earliest first differences are causes, later ones are
usually consequences (an enemy that reached a different place). The report says how far into the runs the comparison
holds (the divergence front: how many words differ, sample by sample).

usage: rate_census.py classify --a RUN30.rcs:30 --b RUN60.rcs:60 [--same RUN30b.rcs] [--log RUN.log] [--skip LO-HI,..]
                               [--out DIR]          writes DIR/census.md, census.json (non per-second words only)
       rate_census.py writers --map xbp_run.map --log RUN.log [--names census.json]   word watch writers by function
       rate_census.py static --tx DIR [--image image.bin --base 0x10000] [--counter 0x3645f4] [--ref ADDR,..]
              frame-counter users, LCG and assumed-30 constants, and references to given addresses, in generated C

Nearest existing: tools/pace_compare.py - compares named words and the camera over set holds; it can't find words
nobody named. port/tools/nativiser_scan.py scans generated C for cost, not for clocks.
"""
from __future__ import annotations

import argparse
import bisect
import json
import math
import os
import re
import struct
import sys


def read_rcs(path: str) -> dict:
    with open(path, "rb") as f:
        d = f.read()
    if d[:4] != b"RCS1":
        raise SystemExit(f"{path}: not a census file")
    _, nr = struct.unpack_from("<II", d, 4)
    o = 12 + 8 * nr
    regions = [struct.unpack_from("<II", d, 12 + 8 * i) for i in range(nr)]
    assert d[o:o + 4] == b"BASE"
    frame, clock, h = struct.unpack_from("<IdQ", d, o + 4)
    o += 24
    first: dict[int, int] = {}
    samples = []
    while o + 20 <= len(d) and d[o:o + 4] == b"SMPL":
        sf, sc, n = struct.unpack_from("<IdI", d, o + 4)
        o += 20
        w = struct.unpack_from(f"<{n}I", d, o) if n else ()
        o += 4 * n
        ch: dict[int, int] = {}
        i = 0
        while i < len(w):
            a = w[i]
            if a & 1:
                first[a & ~3] = w[i + 1]
                ch[a & ~3] = w[i + 2]
                i += 3
            else:
                ch[a] = w[i + 1]
                i += 2
        samples.append((sf, sc, ch))
    return {"path": path, "regions": regions, "frame": frame, "clock": clock, "hash": h, "first": first, "samples": samples}


def series(run: dict, words: list[int], base: dict[int, int], n: int) -> dict[int, list[int]]:
    cur = {w: base[w] for w in words}
    out = {w: [] for w in words}
    for s in range(n):
        for a, v in run["samples"][s][2].items():
            if a in cur:
                cur[a] = v
        for w in words:
            out[w].append(cur[w])
    return out


def f32(u: int) -> float:
    return struct.unpack("<f", struct.pack("<I", u))[0]


def s32(u: int) -> int:
    return u - (1 << 32) if u & 0x80000000 else u


def as_numbers(vals: list[int]) -> tuple[str, list[float]]:
    fl = [f32(v) for v in vals]
    if all(math.isfinite(x) and (x == 0.0 or 1e-6 < abs(x) < 1e7) for x in fl) and any(v & 0x7F800000 for v in vals):
        return "f32", fl
    return "int", [float(s32(v)) for v in vals]


def is_pointer(vals: list[int], lo: int, hi: int) -> bool:
    nz = [v for v in vals if v]
    return bool(nz) and all(lo <= v < hi and v % 4 == 0 for v in nz) and any(abs(s32(a) - s32(b)) >= 0x40 for a, b in zip(vals, vals[1:]))


def slope(t: list[float], y: list[float]) -> float:
    n = len(t)
    mt, my = sum(t) / n, sum(y) / n
    den = sum((x - mt) ** 2 for x in t)
    return sum((x - mt) * (v - my) for x, v in zip(t, y)) / den if den else 0.0


def judge(ta, tb, a, b, v0, kind) -> tuple[str, str, float]:
    if a == b:
        return "per_second", "same", 1.0
    da = [x - v0 for x in a]
    db = [x - v0 for x in b]
    mag = max(abs(x) for x in da + db) or 1.0
    sa, sb = slope(ta, a), slope(tb, b)
    ratio = sb / sa if abs(sa) > 1e-12 else float("inf")
    # fit of B's change against A's change through the baseline: B = r * A
    den = sum(x * x for x in da)
    r = sum(x * y for x, y in zip(da, db)) / den if den else float("inf")
    resid = math.sqrt(sum((y - r * x) ** 2 for x, y in zip(da, db)) / len(da)) / mag if den else 1.0
    close = max(abs(x - y) for x, y in zip(a, b)) / mag
    if close < 0.02:
        return "per_second", f"within 2% (max {close:.3f})", r
    if 0.85 <= r <= 1.15 and resid < 0.1:
        return "per_second", f"change x{r:.2f} (integration step)", r
    if 1.8 <= r <= 2.2 and resid < 0.1 and 1.6 <= ratio <= 2.5:
        return "per_tick", f"change x{r:.2f}, slope x{ratio:.2f}", r
    end_gap = abs(a[-1] - b[-1]) / mag
    if kind == "f32" and (end_gap < 0.1 or (0.3 < r < 4.0 and resid < 0.25)):
        return "smoothing", f"change x{r:.2f}, ends {end_gap:.2f} apart, fit {resid:.2f}", r
    return "not_comparable", f"diverged (change x{r:.2f}, fit {resid:.2f})", r


def parse_skip(log: str | None, skip: str | None) -> list[tuple[int, int]]:
    rs = []
    if log and os.path.exists(log):
        for m in re.finditer(r"stack ([0-9a-f]{8})\.\.([0-9a-f]{8})", open(log, errors="replace").read()):
            rs.append((int(m.group(1), 16) & 0x7FFFFFFF, int(m.group(2), 16) & 0x7FFFFFFF))
    for p in (skip or "").split(","):
        if "-" in p:
            lo, hi = p.split("-")
            rs.append((int(lo, 16), int(hi, 16)))
    return rs


def classify(args) -> None:
    pa, ra = args.a.rsplit(":", 1)
    pb, rb = args.b.rsplit(":", 1)
    A, B = read_rcs(pa), read_rcs(pb)
    S = read_rcs(args.same) if args.same else None
    if A["hash"] != B["hash"] or A["frame"] != B["frame"]:
        print(f"WARNING baseline differs: frame {A['frame']}/{B['frame']} hash {A['hash']:016x}/{B['hash']:016x}")
    n = min(len(A["samples"]), len(B["samples"]), len(S["samples"]) if S else 1 << 30)
    skips = parse_skip(args.log, args.skip)
    base = dict(B["first"])
    base.update(A["first"])
    if S:
        for k, v in S["first"].items():
            base.setdefault(k, v)
    words = sorted(w for w in base if not any(lo <= w < hi for lo, hi in skips))
    sa, sb = series(A, words, base, n), series(B, words, base, n)
    ss = series(S, words, base, n) if S else None
    ta = [A["samples"][s][1] - A["clock"] for s in range(n)]
    tb = [B["samples"][s][1] - B["clock"] for s in range(n)]
    skew = max(abs(x - y) for x, y in zip(ta, tb)) if n else 0.0
    lo, hi = 0x10000, max(g + sz for g, sz in A["regions"])
    dense: dict[int, int] = {}
    for run in (A, B):
        for s in range(n):
            pc: dict[int, int] = {}
            for a in run["samples"][s][2]:
                pc[a >> 12] = pc.get(a >> 12, 0) + 1
            for pg, c in pc.items():
                if c >= 256:
                    dense[pg] = dense.get(pg, 0) + 1
    bulk = {pg for pg, c in dense.items() if c >= max(2, n // 2)}
    counts = {"per_second": 0, "per_tick": 0, "smoothing": 0, "not_comparable": 0, "buffer": 0}
    why_nc = {"pointer": 0, "noise": 0, "events": 0, "diverged": 0}
    front = [0] * n
    noise_front = [0] * n
    rows = []
    for w in words:
        if (w >> 12) in bulk:
            counts["buffer"] += 1
            continue
        a, b = sa[w], sb[w]
        fd = next((s for s in range(n) if a[s] != b[s]), None)
        end = n if fd is None else min(n, fd + 8)
        a, b, twa, twb = a[:end], b[:end], ta[:end], tb[:end]
        if fd is not None:
            front[fd] += 1
        if ss is not None:
            nd = next((s for s in range(n) if sa[w][s] != ss[w][s]), None)
            if nd is not None:
                noise_front[nd] += 1
                counts["not_comparable"] += 1
                why_nc["noise"] += 1
                continue
        if is_pointer([base[w]] + a + b, lo, hi):
            counts["not_comparable"] += 1
            why_nc["pointer"] += 1
            continue
        kind, na = as_numbers([base[w]] + a)
        _, nb = as_numbers([base[w]] + b)
        if kind == "f32":
            nb = [f32(v) for v in [base[w]] + b]
        steps = sum(1 for x, y in zip(na, na[1:]) if x != y)
        if steps < 3 and na[1:] != nb[1:]:
            cls, how, r = "not_comparable", f"event timing ({steps} change{'s' if steps != 1 else ''} at 30)", float("nan")
        else:
            cls, how, r = judge(twa, twb, na[1:], nb[1:], na[0], kind)
        counts[cls] += 1
        if cls == "not_comparable":
            why_nc["events" if how.startswith("event") else "diverged"] += 1
        if cls != "per_second":
            rows.append({"addr": f"{w:08x}", "class": cls, "type": kind, "how": how, "ratio": round(r, 3) if math.isfinite(r) else None,
                         "first_diff_s": round(ta[fd] / 1000, 2) if fd is not None else None, "base": na[0],
                         "a": [round(x, 4) for x in na[1:]], "b": [round(x, 4) for x in nb[1:]]})
    rows.sort(key=lambda r: ({"per_tick": 0, "smoothing": 1, "not_comparable": 2}[r["class"]], r["first_diff_s"] or 0))
    cum, cum_n, fr = 0, 0, []
    for s in range(n):
        cum += front[s]
        cum_n += noise_front[s]
        fr.append({"t_s": round(ta[s] / 1000, 2), "differ_a_b": cum, "differ_a_same": cum_n})
    out = {"a": pa, "b": pb, "same": args.same, "rates": [int(ra), int(rb)], "baseline_frame": A["frame"],
           "hash_match": A["hash"] == B["hash"] and (not S or S["hash"] == A["hash"]), "samples": n, "clock_skew_ms": round(skew, 3),
           "words": len(words), "skipped_ranges": len(skips), "counts": counts, "not_comparable_why": why_nc, "front": fr, "rows": rows}
    os.makedirs(args.out, exist_ok=True)
    json.dump(out, open(os.path.join(args.out, "census.json"), "w"), indent=1)
    md = [f"# Rate census: {os.path.basename(pa)} ({ra}) against {os.path.basename(pb)} ({rb})", "",
          f"Baseline frame {A['frame']}, memory hash match: {out['hash_match']}; {n} samples; worst clock skew {skew:.1f} ms; "
          f"{len(words)} changing words ({len(skips)} stack ranges skipped, {len(bulk)} buffer pages).", "",
          "| Class | Words |", "|---|---|"] + [f"| {k} | {v} |" for k, v in counts.items()] + [
          "", f"Not comparable: {why_nc}", "", "| t (s) | differ 30 vs 60 | differ 30 vs 30 |", "|---|---|---|"] + [
          f"| {f['t_s']} | {f['differ_a_b']} | {f['differ_a_same']} |" for f in fr] + [
          "", "| Word | Class | Type | How | First differs (s) | Base | 30 (first 6) | 60 (first 6) |", "|---|---|---|---|---|---|---|---|"] + [
          f"| {r['addr']} | {r['class']} | {r['type']} | {r['how']} | {r['first_diff_s']} | {r['base']:.4g} | {r['a'][:6]} | {r['b'][:6]} |"
          for r in rows if r["class"] != "not_comparable"][:400]
    open(os.path.join(args.out, "census.md"), "w").write("\n".join(md) + "\n")
    print(json.dumps({k: out[k] for k in ("hash_match", "samples", "clock_skew_ms", "words", "counts", "not_comparable_why")}))


def read_map(path: str) -> tuple[list[int], list[str]]:
    pref, syms = 0x140000000, []
    for line in open(path, errors="replace"):
        m = re.match(r"\s*Preferred load address is ([0-9a-fA-F]+)", line)
        if m:
            pref = int(m.group(1), 16)
        m = re.match(r"\s*[0-9a-fA-F]{4}:[0-9a-fA-F]{8}\s+(\S+)\s+([0-9a-fA-F]{16})\s", line)
        if m:
            syms.append((int(m.group(2), 16) - pref, m.group(1)))
    syms.sort()
    return [s[0] for s in syms], [s[1] for s in syms]


def writers(args) -> None:
    addrs, names = read_map(args.map)
    hits: dict[str, list] = {}
    for m in re.finditer(r"word watch: ([0-9a-f]{8}) written by rva ([0-9a-f]+): (\d+) writes, first at frame (\d+), last value ([0-9a-f]{8})",
                         open(args.log, errors="replace").read()):
        rva = int(m.group(2), 16)
        i = bisect.bisect_right(addrs, rva) - 1
        fn = names[i] if i >= 0 else "?"
        g = re.search(r"xb_fn_([0-9a-f]{8})", fn)
        hits.setdefault(m.group(1), []).append({"fn": g.group(1) if g else fn, "writes": int(m.group(3)), "frame": int(m.group(4)), "last": m.group(5)})
    json.dump(hits, sys.stdout, indent=1)
    print()


FLOATS = {"30.0f": 0x41F00000, "1/30f": 0x3D088889, "60.0f": 0x42700000, "1/60f": 0x3C888889, "0.033f": 0x3D072B02}
DOUBLES = {"30.0": 0x403E000000000000, "1/30": 0x3FA1111111111111, "1/60": 0x3F91111111111111, "0.033": 0x3FA0E5604189374C}
LCG = {"msvc rand 214013": 0x343FD, "msvc 2531011": 0x269EC3, "numerical recipes 1664525": 0x19660D, "ansi 1103515245": 0x41C64E6D}


def static(args) -> None:
    files = sorted(os.listdir(args.tx))
    res = {"counter_users": [], "lcg": {}, "refs": {}}
    refs = [int(x, 16) for x in (args.ref or "").split(",") if x]
    cnt = f"0x{int(args.counter, 16):x}u" if args.counter else None
    for fn in files:
        if not fn.endswith(".c"):
            continue
        t = open(os.path.join(args.tx, fn), errors="replace").read()
        name = fn[:-2]
        if cnt and f"rd32({cnt})" in t:
            res["counter_users"].append({"fn": name, "div": " div */" in t, "and1": "& 0x1u" in t, "writes": f"wr32({cnt}" in t})
        for k, v in LCG.items():
            if f"0x{v:x}u" in t:
                res["lcg"].setdefault(k, []).append(name)
        for r in refs:
            if f"0x{r:x}u" in t:
                res["refs"].setdefault(f"{r:08x}", []).append(name)
    if args.image:
        img = open(args.image, "rb").read()
        base = int(args.base, 16)
        res["image_constants"] = {}
        for k, v in FLOATS.items():
            res["image_constants"][k] = [f"{base + m.start():08x}" for m in re.finditer(re.escape(struct.pack("<I", v)), img)][:20]
        for k, v in DOUBLES.items():
            res["image_constants"][k] = [f"{base + m.start():08x}" for m in re.finditer(re.escape(struct.pack("<Q", v)), img)][:20]
        res["image_refs"] = {f"{r:08x}": [f"{base + m.start():08x}" for m in re.finditer(re.escape(struct.pack("<I", r)), img)][:20] for r in refs}
    json.dump(res, sys.stdout, indent=1)
    print()


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = p.add_subparsers(dest="cmd", required=True)
    c = sub.add_parser("classify")
    c.add_argument("--a", required=True)
    c.add_argument("--b", required=True)
    c.add_argument("--same")
    c.add_argument("--log")
    c.add_argument("--skip")
    c.add_argument("--out", default="census")
    w = sub.add_parser("writers")
    w.add_argument("--map", required=True)
    w.add_argument("--log", required=True)
    s = sub.add_parser("static")
    s.add_argument("--tx", required=True)
    s.add_argument("--image")
    s.add_argument("--base", default="0x0")
    s.add_argument("--counter")
    s.add_argument("--ref")
    a = p.parse_args()
    {"classify": classify, "writers": writers, "static": static}[a.cmd](a)


if __name__ == "__main__":
    main()
