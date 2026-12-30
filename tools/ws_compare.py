"""Do two machines (or compilers) give the same analysis of one game? Catalog, harnesses, translated C and verdicts, function by function.

usage: py -3.12 tools/ws_compare.py KEY OTHER [--json FILE]     exit 0 when all that both hold is the same, else 1
  KEY, OTHER   two workspaces of the same game at the same kit commit (a decomp folder each); for a run on a server, its copy home
Prints one line for each of: catalog (functions, their body ranges), harness (vectors, expected results, summary, meta, oracle stamp), C (the
translator's text), verdict; how many both hold, how many are equal, the first that differ. A function only one side finished
is counted apart (a prepare has a time limit, so a slower machine can end with fewer), never as equal.

Nearest existing: tools/bench_rawc.py compare_harness (used here for the harness part) - it compares a bench's copy with its own
workspace, harness files only; census_diff.py lists what a re-census of one workspace changed.
"""
import argparse
import json
import pathlib
import sys

import bench_rawc
import judge_platform


def bodies(ws):
    """{address: its lines} of state/function_bodies.txt (one line a body range): the census as every later stage reads it."""
    f, out = ws / "state" / "function_bodies.txt", {}
    for ln in f.read_text(encoding="utf-8").splitlines() if f.is_file() else ():
        if ln.strip():
            out.setdefault(ln.split()[0], []).append(ln.strip())
    return out


def c_text(ws, addr):
    for f in (ws / "runs" / addr / "translated" / "work.c", ws / "matched" / f"{addr}.c"):
        if f.is_file():
            return f.read_bytes().replace(b"\r\n", b"\n")
    return None


def pair(name, a, b):
    both = sorted(set(a) & set(b))
    diff = [k for k in both if a[k] != b[k]]
    return {"part": name, "both": len(both), "equal": len(both) - len(diff), "only_key": len(set(a) - set(b)), "only_other": len(set(b) - set(a)),
            "differ": [f"{k}: {a[k][:60]!s} | {b[k][:60]!s}" if name == "verdict" else k for k in diff][:20]}


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("key", type=pathlib.Path)
    ap.add_argument("other", type=pathlib.Path)
    ap.add_argument("--json", type=pathlib.Path)
    a = ap.parse_args()
    va, vb, ja, jb = *map(judge_platform.verdicts, (a.key, a.other)), *map(judge_platform.held, (a.key, a.other))
    held = lambda ws: {p.parent.name for p in ws.glob("harness/*/meta.json")}  # noqa: E731
    ha, hb = held(a.key), held(a.other)
    h = bench_rawc.compare_harness(a.key, a.other, sorted(ha & hb))
    out = [pair("catalog", bodies(a.key), bodies(a.other)),
           {"part": "harness", "both": h["compared"], "equal": min([h[f] for f in bench_rawc.HARNESS_FILES] + [h["stamp_equal"]]),
            "only_key": len(ha - hb), "only_other": len(hb - ha), "differ": h["differ"], "files": {f: h[f] for f in (*bench_rawc.HARNESS_FILES, "stamp_equal")}}]
    ca, cb = ({x: t for x in v if (t := c_text(ws, x)) is not None} for ws, v in ((a.key, va), (a.other, vb)))
    out += [pair("C", ca, cb), pair("verdict", va, vb)]
    who = lambda j, v: ", ".join(f"{n} by {w}" for w, n in [*((w, len(x)) for w, x in j.items()), ("MSVC on Windows", len(v) - sum(map(len, j.values())))] if n)  # noqa: E731
    print(f"key's verdicts: {who(ja, va)}; other's: {who(jb, vb)} (one with too few vectors was never compiled)")
    for r in out:
        print(f"{r['part']:8} {r['equal']} of {r['both']} equal; only key {r['only_key']}, only other {r['only_other']}" + "".join(f"\n    {d}" for d in r["differ"][:8]))
    bare = [(ws, len(h - set(v))) for ws, h, v in ((a.key, ha, va), (a.other, hb, vb)) if h - set(v)]  # prepared, never judged
    for ws, n in bare:
        print(f"{n} prepared function(s) without a verdict in {ws}")
    ok = not bare and all(r["equal"] == r["both"] for r in out) and all(r["both"] for r in out)
    print("SAME" if ok else "NOT THE SAME")
    if a.json:
        a.json.write_text(json.dumps({"same": ok, "parts": out, "key_by": who(ja, va), "other_by": who(jb, vb)}, indent=1), encoding="utf-8")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
